#include "engine/controls/aiautomixplancontrol.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#ifndef AI_AUTOMIX_PLAN_STANDALONE
#include "audio/frame.h"
#include "control/controlproxy.h"
#include "engine/channels/enginechannel.h"
#include "engine/enginebuffer.h"
#include "engine/enginemixer.h"
#endif

namespace mixxx::ai {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinValidBpm = 20.0;
constexpr double kMaxValidBpm = 400.0;
constexpr double kWriteEpsilon = 1e-6;

void copyTruncated(char* dst, size_t dstSize, std::string_view src) noexcept {
    if (dstSize == 0) {
        return;
    }
    const size_t n = std::min(src.size(), dstSize - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool parseParamName(std::string_view name, PlanParam* outParam) noexcept {
    if (name == "volume") {
        *outParam = PlanParam::Volume;
        return true;
    }
    if (name == "eq_low") {
        *outParam = PlanParam::EqLow;
        return true;
    }
    if (name == "eq_mid") {
        *outParam = PlanParam::EqMid;
        return true;
    }
    if (name == "eq_high") {
        *outParam = PlanParam::EqHigh;
        return true;
    }
    if (name == "filter") {
        *outParam = PlanParam::Filter;
        return true;
    }
    if (name == "fx_wet") {
        *outParam = PlanParam::FxWet;
        return true;
    }
    return false;
}

bool parseInterpName(std::string_view name, CurveInterp* outInterp) noexcept {
    if (name == "linear") {
        *outInterp = CurveInterp::Linear;
        return true;
    }
    if (name == "cos" || name == "cosine" || name == "raised_cosine") {
        *outInterp = CurveInterp::Cos;
        return true;
    }
    if (name == "step") {
        *outInterp = CurveInterp::Step;
        return true;
    }
    return false;
}

PlanTechnique parseTechniqueName(std::string_view name) noexcept {
    if (name == "bass_swap_live") {
        return PlanTechnique::BassSwapLive;
    }
    if (name == "intro_over_outro") {
        return PlanTechnique::IntroOverOutro;
    }
    if (name == "outro_loop_extend") {
        return PlanTechnique::OutroLoopExtend;
    }
    if (name == "phrase_filter_echo_exit") {
        return PlanTechnique::PhraseFilterEchoExit;
    }
    return PlanTechnique::Unknown;
}

double defaultParamValue(PlanParam param) noexcept {
    switch (param) {
    case PlanParam::Volume:
    case PlanParam::EqLow:
    case PlanParam::EqMid:
    case PlanParam::EqHigh:
        return 1.0;
    case PlanParam::Filter:
        return 0.5;
    case PlanParam::FxWet:
    case PlanParam::Count:
    default:
        return 0.0;
    }
}

/// Minimal, strict RFC-8259 recursive-descent JSON reader for GUI/control-thread parsing.
/// Zero external dependencies so identical production code runs in both Mixxx and standalone tests.
class JsonReader {
  public:
    explicit JsonReader(std::string_view input)
            : m_input(input) {
    }

    void skipWs() {
        while (m_pos < m_input.size()) {
            const char c = m_input[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool eof() {
        skipWs();
        return m_pos >= m_input.size();
    }

    bool consumeChar(char expected) {
        skipWs();
        if (m_pos < m_input.size() && m_input[m_pos] == expected) {
            ++m_pos;
            return true;
        }
        return false;
    }

    char peek() {
        skipWs();
        return (m_pos < m_input.size()) ? m_input[m_pos] : '\0';
    }

    bool parseString(std::string* out) {
        skipWs();
        if (m_pos >= m_input.size() || m_input[m_pos] != '"') {
            return setError("Expected '\"' for string");
        }
        ++m_pos;
        std::string result;
        while (m_pos < m_input.size()) {
            const char c = m_input[m_pos++];
            if (c == '"') {
                if (out) {
                    *out = std::move(result);
                }
                return true;
            }
            if (c == '\\') {
                if (m_pos >= m_input.size()) {
                    return setError("Unterminated string escape");
                }
                const char esc = m_input[m_pos++];
                switch (esc) {
                case '"':
                    result.push_back('"');
                    break;
                case '\\':
                    result.push_back('\\');
                    break;
                case '/':
                    result.push_back('/');
                    break;
                case 'b':
                    result.push_back('\b');
                    break;
                case 'f':
                    result.push_back('\f');
                    break;
                case 'n':
                    result.push_back('\n');
                    break;
                case 'r':
                    result.push_back('\r');
                    break;
                case 't':
                    result.push_back('\t');
                    break;
                case 'u': {
                    if (m_pos + 4 > m_input.size()) {
                        return setError("Incomplete \\uXXXX escape");
                    }
                    unsigned int codepoint = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = m_input[m_pos++];
                        codepoint <<= 4;
                        if (h >= '0' && h <= '9') {
                            codepoint |= static_cast<unsigned int>(h - '0');
                        } else if (h >= 'a' && h <= 'f') {
                            codepoint |= static_cast<unsigned int>(10 + (h - 'a'));
                        } else if (h >= 'A' && h <= 'F') {
                            codepoint |= static_cast<unsigned int>(10 + (h - 'A'));
                        } else {
                            return setError("Invalid hex digit in \\uXXXX escape");
                        }
                    }
                    if (codepoint < 0x80) {
                        result.push_back(static_cast<char>(codepoint));
                    } else if (codepoint < 0x800) {
                        result.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
                        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                    } else {
                        result.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
                        result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
                        result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                    }
                    break;
                }
                default:
                    return setError("Invalid escape character in string");
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return setError("Unescaped control character in string");
            } else {
                result.push_back(c);
            }
        }
        return setError("Unterminated JSON string");
    }

    bool parseNumber(double* out) {
        skipWs();
        const size_t start = m_pos;
        if (m_pos < m_input.size() && m_input[m_pos] == '-') {
            ++m_pos;
        }
        if (m_pos >= m_input.size() || !std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
            return setError("Invalid JSON number");
        }
        if (m_input[m_pos] == '0') {
            ++m_pos;
        } else {
            while (m_pos < m_input.size() &&
                    std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
                ++m_pos;
            }
        }
        if (m_pos < m_input.size() && m_input[m_pos] == '.') {
            ++m_pos;
            if (m_pos >= m_input.size() ||
                    !std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
                return setError("Invalid fractional part in JSON number");
            }
            while (m_pos < m_input.size() &&
                    std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
                ++m_pos;
            }
        }
        if (m_pos < m_input.size() && (m_input[m_pos] == 'e' || m_input[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_input.size() && (m_input[m_pos] == '+' || m_input[m_pos] == '-')) {
                ++m_pos;
            }
            if (m_pos >= m_input.size() ||
                    !std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
                return setError("Invalid exponent in JSON number");
            }
            while (m_pos < m_input.size() &&
                    std::isdigit(static_cast<unsigned char>(m_input[m_pos]))) {
                ++m_pos;
            }
        }
        const std::string token(m_input.substr(start, m_pos - start));
        char* endPtr = nullptr;
        const double val = std::strtod(token.c_str(), &endPtr);
        if (!endPtr || *endPtr != '\0' || !std::isfinite(val)) {
            return setError("Failed to convert JSON number");
        }
        if (out) {
            *out = val;
        }
        return true;
    }

    bool parseInt(int* out) {
        double d = 0.0;
        if (!parseNumber(&d)) {
            return false;
        }
        if (out) {
            *out = static_cast<int>(std::lround(d));
        }
        return true;
    }

    bool parseBool(bool* out) {
        skipWs();
        if (m_input.substr(m_pos, 4) == "true") {
            m_pos += 4;
            if (out) {
                *out = true;
            }
            return true;
        }
        if (m_input.substr(m_pos, 5) == "false") {
            m_pos += 5;
            if (out) {
                *out = false;
            }
            return true;
        }
        return setError("Expected JSON boolean");
    }

    bool parseNull() {
        skipWs();
        if (m_input.substr(m_pos, 4) == "null") {
            m_pos += 4;
            return true;
        }
        return setError("Expected JSON null");
    }

    bool skipValue(int depth = 0) {
        if (depth > 32) {
            return setError("JSON nesting depth exceeded");
        }
        const char c = peek();
        if (c == '"') {
            return parseString(nullptr);
        }
        if (c == '{') {
            consumeChar('{');
            if (consumeChar('}')) {
                return true;
            }
            while (true) {
                if (!parseString(nullptr) || !consumeChar(':') || !skipValue(depth + 1)) {
                    return false;
                }
                if (consumeChar(',')) {
                    continue;
                }
                if (consumeChar('}')) {
                    return true;
                }
                return setError("Expected ',' or '}' in JSON object");
            }
        }
        if (c == '[') {
            consumeChar('[');
            if (consumeChar(']')) {
                return true;
            }
            while (true) {
                if (!skipValue(depth + 1)) {
                    return false;
                }
                if (consumeChar(',')) {
                    continue;
                }
                if (consumeChar(']')) {
                    return true;
                }
                return setError("Expected ',' or ']' in JSON array");
            }
        }
        if (c == 't' || c == 'f') {
            return parseBool(nullptr);
        }
        if (c == 'n') {
            return parseNull();
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(nullptr);
        }
        return setError("Unexpected token in JSON value");
    }

    const std::string& error() const {
        return m_error;
    }

    bool setError(std::string msg) {
        if (m_error.empty()) {
            m_error = std::move(msg);
        }
        return false;
    }

  private:
    std::string_view m_input;
    size_t m_pos = 0;
    std::string m_error;
};

bool parseLoopExtendObject(JsonReader& r, CompiledLoopExtend* out) {
    if (r.peek() == 'n') {
        r.parseNull();
        out->enabled = false;
        return true;
    }
    if (!r.consumeChar('{')) {
        return r.setError("loop_extend must be a JSON object");
    }
    if (r.consumeChar('}')) {
        return true;
    }
    while (true) {
        std::string key;
        if (!r.parseString(&key) || !r.consumeChar(':')) {
            return false;
        }
        if (key == "enabled") {
            if (!r.parseBool(&out->enabled)) {
                return false;
            }
        } else if (key == "deck") {
            if (!r.parseInt(&out->deck)) {
                return false;
            }
        } else if (key == "loop_start_sec") {
            if (!r.parseNumber(&out->loopStartSec)) {
                return false;
            }
        } else if (key == "loop_bars") {
            if (!r.parseNumber(&out->loopBars)) {
                return false;
            }
        } else {
            if (!r.skipValue()) {
                return false;
            }
        }
        if (r.consumeChar(',')) {
            continue;
        }
        if (r.consumeChar('}')) {
            return true;
        }
        return r.setError("Expected ',' or '}' in loop_extend");
    }
}

bool parseTempoRideBackObject(JsonReader& r, CompiledTempoRideBack* out) {
    if (r.peek() == 'n') {
        r.parseNull();
        out->enabled = false;
        return true;
    }
    if (!r.consumeChar('{')) {
        return r.setError("tempo_ride_back must be a JSON object");
    }
    if (r.consumeChar('}')) {
        return true;
    }
    while (true) {
        std::string key;
        if (!r.parseString(&key) || !r.consumeChar(':')) {
            return false;
        }
        if (key == "enabled") {
            if (!r.parseBool(&out->enabled)) {
                return false;
            }
        } else if (key == "deck") {
            if (!r.parseInt(&out->deck)) {
                return false;
            }
        } else if (key == "start_bar") {
            if (!r.parseNumber(&out->startBar)) {
                return false;
            }
        } else if (key == "duration_bars") {
            if (!r.parseNumber(&out->durationBars)) {
                return false;
            }
        } else if (key == "from_bpm") {
            if (!r.parseNumber(&out->fromBpm)) {
                return false;
            }
        } else if (key == "to_bpm") {
            if (!r.parseNumber(&out->toBpm)) {
                return false;
            }
        } else {
            if (!r.skipValue()) {
                return false;
            }
        }
        if (r.consumeChar(',')) {
            continue;
        }
        if (r.consumeChar('}')) {
            return true;
        }
        return r.setError("Expected ',' or '}' in tempo_ride_back");
    }
}

bool parseCurvePointObject(JsonReader& r, CurvePoint* out) {
    if (!r.consumeChar('{')) {
        return r.setError("Curve point must be a JSON object");
    }
    bool hasBar = false;
    bool hasValue = false;
    *out = CurvePoint{};
    if (r.consumeChar('}')) {
        return r.setError("Curve point missing required bar/value");
    }
    while (true) {
        std::string key;
        if (!r.parseString(&key) || !r.consumeChar(':')) {
            return false;
        }
        if (key == "bar") {
            if (!r.parseNumber(&out->bar)) {
                return false;
            }
            hasBar = true;
        } else if (key == "value") {
            if (!r.parseNumber(&out->value)) {
                return false;
            }
            hasValue = true;
        } else if (key == "interp") {
            std::string interpStr;
            if (!r.parseString(&interpStr)) {
                return false;
            }
            if (!parseInterpName(interpStr, &out->interp)) {
                return r.setError("Unknown curve interp: " + interpStr);
            }
            out->hasExplicitInterp = true;
        } else {
            if (!r.skipValue()) {
                return false;
            }
        }
        if (r.consumeChar(',')) {
            continue;
        }
        if (r.consumeChar('}')) {
            if (!hasBar || !hasValue) {
                return r.setError("Curve point missing required 'bar' or 'value'");
            }
            return true;
        }
        return r.setError("Expected ',' or '}' in curve point");
    }
}

bool parseCurveObject(JsonReader& r, CompiledCurve* out) {
    if (!r.consumeChar('{')) {
        return r.setError("Curve entry must be a JSON object");
    }
    *out = CompiledCurve{};
    bool hasDeck = false;
    bool hasParam = false;
    bool hasPoints = false;
    if (r.consumeChar('}')) {
        return r.setError("Empty curve object");
    }
    while (true) {
        std::string key;
        if (!r.parseString(&key) || !r.consumeChar(':')) {
            return false;
        }
        if (key == "deck") {
            if (!r.parseInt(&out->deck)) {
                return false;
            }
            hasDeck = true;
        } else if (key == "param") {
            std::string paramStr;
            if (!r.parseString(&paramStr)) {
                return false;
            }
            if (!parseParamName(paramStr, &out->param)) {
                return r.setError("Unknown curve param: " + paramStr);
            }
            hasParam = true;
        } else if (key == "points") {
            if (!r.consumeChar('[')) {
                return r.setError("Curve 'points' must be an array");
            }
            out->pointCount = 0;
            if (!r.consumeChar(']')) {
                while (true) {
                    if (out->pointCount >= kMaxCurvePoints) {
                        return r.setError("Too many points in curve (max 64)");
                    }
                    if (!parseCurvePointObject(r, &out->points[out->pointCount])) {
                        return false;
                    }
                    ++out->pointCount;
                    if (r.consumeChar(',')) {
                        continue;
                    }
                    if (r.consumeChar(']')) {
                        break;
                    }
                    return r.setError("Expected ',' or ']' in curve points");
                }
            }
            hasPoints = true;
        } else {
            if (!r.skipValue()) {
                return false;
            }
        }
        if (r.consumeChar(',')) {
            continue;
        }
        if (r.consumeChar('}')) {
            if (!hasDeck || !hasParam || !hasPoints || out->pointCount <= 0) {
                return r.setError("Curve missing required deck, param, or non-empty points");
            }
            if (out->deck < 1 || out->deck > kMaxPlanDecks) {
                return r.setError("Curve deck out of range (1..4)");
            }
            std::stable_sort(
                    out->points.begin(),
                    out->points.begin() + out->pointCount,
                    [](const CurvePoint& a, const CurvePoint& b) {
                        return a.bar < b.bar;
                    });
            return true;
        }
        return r.setError("Expected ',' or '}' in curve object");
    }
}

} // namespace

const char* planStateToString(PlanState state) noexcept {
    switch (state) {
    case PlanState::Idle:
        return "idle";
    case PlanState::Armed:
        return "armed";
    case PlanState::Active:
        return "active";
    case PlanState::RideBack:
        return "ride_back";
    case PlanState::Completed:
        return "completed";
    case PlanState::Cancelled:
        return "cancelled";
    }
    return "idle";
}

const char* planParamToString(PlanParam param) noexcept {
    switch (param) {
    case PlanParam::Volume:
        return "volume";
    case PlanParam::EqLow:
        return "eq_low";
    case PlanParam::EqMid:
        return "eq_mid";
    case PlanParam::EqHigh:
        return "eq_high";
    case PlanParam::Filter:
        return "filter";
    case PlanParam::FxWet:
        return "fx_wet";
    case PlanParam::Count:
    default:
        return "unknown";
    }
}

double clampParamValue(PlanParam param, double value) noexcept {
    if (!std::isfinite(value)) {
        return defaultParamValue(param);
    }
    switch (param) {
    case PlanParam::Volume:
    case PlanParam::Filter:
    case PlanParam::FxWet:
        return std::clamp(value, 0.0, 1.0);
    case PlanParam::EqLow:
    case PlanParam::EqMid:
    case PlanParam::EqHigh:
        return std::clamp(value, 0.0, 4.0);
    case PlanParam::Count:
    default:
        return value;
    }
}

double evaluateCurve(const CompiledCurve& curve, double bar) noexcept {
    if (curve.pointCount <= 0) {
        return defaultParamValue(curve.param);
    }
    if (curve.pointCount == 1 || bar <= curve.points[0].bar) {
        return clampParamValue(curve.param, curve.points[0].value);
    }
    const int lastIdx = curve.pointCount - 1;
    if (bar >= curve.points[lastIdx].bar) {
        return clampParamValue(curve.param, curve.points[lastIdx].value);
    }

    for (int i = 0; i < lastIdx; ++i) {
        const CurvePoint& p0 = curve.points[i];
        const CurvePoint& p1 = curve.points[i + 1];
        if (bar >= p0.bar && bar < p1.bar) {
            const double span = p1.bar - p0.bar;
            if (span <= 1e-12) {
                return clampParamValue(curve.param, p1.value);
            }
            const CurveInterp mode = p1.hasExplicitInterp ? p1.interp : p0.interp;
            double v = p0.value;
            if (mode == CurveInterp::Step) {
                v = p0.value;
            } else {
                const double t = std::clamp((bar - p0.bar) / span, 0.0, 1.0);
                if (mode == CurveInterp::Cos) {
                    const double w = 0.5 * (1.0 - std::cos(kPi * t));
                    v = p0.value + w * (p1.value - p0.value);
                } else {
                    v = p0.value + t * (p1.value - p0.value);
                }
            }
            return clampParamValue(curve.param, v);
        }
    }
    return clampParamValue(curve.param, curve.points[lastIdx].value);
}

double computeRideBackBpm(const CompiledTempoRideBack& rb, double bar) noexcept {
    if (!rb.enabled) {
        return rb.toBpm;
    }
    if (bar <= rb.startBar) {
        return rb.fromBpm;
    }
    if (rb.durationBars <= 1e-9 || bar >= rb.startBar + rb.durationBars) {
        return rb.toBpm;
    }
    const double u = std::clamp((bar - rb.startBar) / rb.durationBars, 0.0, 1.0);
    const double w = 0.5 * (1.0 - std::cos(kPi * u));
    return rb.fromBpm + w * (rb.toBpm - rb.fromBpm);
}

double computeRideBackRateRatio(
        const CompiledTempoRideBack& rb,
        double nativeBpm,
        double bar) noexcept {
    if (!std::isfinite(nativeBpm) || nativeBpm < kMinValidBpm) {
        return 1.0;
    }
    const double bpm = computeRideBackBpm(rb, bar);
    const double ratio = bpm / nativeBpm;
    return std::clamp(ratio, 0.25, 4.0);
}

bool parseTransitionPlanJson(
        std::string_view jsonText,
        CompiledPlan* outPlan,
        std::string* outError) {
    if (!outPlan) {
        if (outError) {
            *outError = "Null outPlan pointer";
        }
        return false;
    }

    CompiledPlan plan{};
    JsonReader r(jsonText);
    if (!r.consumeChar('{')) {
        if (outError) {
            *outError = "TransitionPlan JSON must be an object";
        }
        return false;
    }

    bool hasSchemaVersion = false;
    bool hasSyncBpm = false;
    bool hasExitEnd = false;
    bool hasBDrop = false;
    bool hasLoopDeck = false;
    bool hasRideDeck = false;

    if (!r.consumeChar('}')) {
        while (true) {
            std::string key;
            if (!r.parseString(&key) || !r.consumeChar(':')) {
                if (outError) {
                    *outError = r.error();
                }
                return false;
            }
            if (key == "schema_version") {
                if (!r.parseInt(&plan.schemaVersion)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasSchemaVersion = true;
            } else if (key == "plan_id") {
                std::string s;
                if (!r.parseString(&s)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                copyTruncated(plan.planId, sizeof(plan.planId), s);
            } else if (key == "technique") {
                std::string s;
                if (!r.parseString(&s)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                plan.technique = parseTechniqueName(s);
            } else if (key == "src_deck") {
                if (!r.parseInt(&plan.srcDeck)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "dst_deck") {
                if (!r.parseInt(&plan.dstDeck)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "a_path") {
                std::string s;
                if (!r.parseString(&s)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                copyTruncated(plan.aPath, sizeof(plan.aPath), s);
            } else if (key == "b_path") {
                std::string s;
                if (!r.parseString(&s)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                copyTruncated(plan.bPath, sizeof(plan.bPath), s);
            } else if (key == "a_bpm") {
                if (!r.parseNumber(&plan.aBpm)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "b_bpm") {
                if (!r.parseNumber(&plan.bBpm)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "sync_bpm") {
                if (!r.parseNumber(&plan.syncBpm)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasSyncBpm = true;
            } else if (key == "a_exit_start_sec") {
                if (!r.parseNumber(&plan.aExitStartSec)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "a_exit_end_sec") {
                if (!r.parseNumber(&plan.aExitEndSec)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasExitEnd = true;
            } else if (key == "b_entry_start_sec") {
                if (!r.parseNumber(&plan.bEntryStartSec)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "b_drop_sec") {
                if (!r.parseNumber(&plan.bDropSec)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasBDrop = true;
            } else if (key == "total_bars") {
                if (!r.parseNumber(&plan.totalBars)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            } else if (key == "loop_extend") {
                plan.loopExtend.deck = 0;
                if (!parseLoopExtendObject(r, &plan.loopExtend)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasLoopDeck = (plan.loopExtend.deck != 0);
            } else if (key == "tempo_ride_back") {
                plan.tempoRideBack.deck = 0;
                if (!parseTempoRideBackObject(r, &plan.tempoRideBack)) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
                hasRideDeck = (plan.tempoRideBack.deck != 0);
            } else if (key == "curves") {
                if (!r.consumeChar('[')) {
                    if (outError) {
                        *outError = "curves must be a JSON array";
                    }
                    return false;
                }
                plan.curveCount = 0;
                if (!r.consumeChar(']')) {
                    while (true) {
                        if (plan.curveCount >= kMaxPlanCurves) {
                            if (outError) {
                                *outError = "Too many curves in TransitionPlan (max 24)";
                            }
                            return false;
                        }
                        if (!parseCurveObject(r, &plan.curves[plan.curveCount])) {
                            if (outError) {
                                *outError = r.error();
                            }
                            return false;
                        }
                        ++plan.curveCount;
                        if (r.consumeChar(',')) {
                            continue;
                        }
                        if (r.consumeChar(']')) {
                            break;
                        }
                        if (outError) {
                            *outError = "Expected ',' or ']' in curves array";
                        }
                        return false;
                    }
                }
            } else {
                if (!r.skipValue()) {
                    if (outError) {
                        *outError = r.error();
                    }
                    return false;
                }
            }

            if (r.consumeChar(',')) {
                continue;
            }
            if (r.consumeChar('}')) {
                break;
            }
            if (outError) {
                *outError = "Expected ',' or '}' in TransitionPlan root object";
            }
            return false;
        }
    }

    if (!r.eof()) {
        if (outError) {
            *outError = "Trailing garbage after TransitionPlan JSON";
        }
        return false;
    }

    // Semantic validation
    if (!hasSchemaVersion || plan.schemaVersion != kPlanSchemaVersion) {
        if (outError) {
            *outError = "Unsupported or missing schema_version (expected 1)";
        }
        return false;
    }
    if (plan.srcDeck < 1 || plan.srcDeck > kMaxPlanDecks ||
            plan.dstDeck < 1 || plan.dstDeck > kMaxPlanDecks ||
            plan.srcDeck == plan.dstDeck) {
        if (outError) {
            *outError = "src_deck and dst_deck must be distinct values in 1..4";
        }
        return false;
    }
    if (plan.aBpm < kMinValidBpm || plan.aBpm > kMaxValidBpm ||
            plan.bBpm < kMinValidBpm || plan.bBpm > kMaxValidBpm) {
        if (outError) {
            *outError = "a_bpm and b_bpm must be within (20, 400)";
        }
        return false;
    }
    if (!hasSyncBpm || plan.syncBpm <= 0.0) {
        plan.syncBpm = plan.aBpm;
    }
    if (plan.syncBpm < kMinValidBpm || plan.syncBpm > kMaxValidBpm) {
        if (outError) {
            *outError = "sync_bpm out of valid range (20, 400)";
        }
        return false;
    }
    if (plan.totalBars <= 0.0 || !std::isfinite(plan.totalBars)) {
        if (outError) {
            *outError = "total_bars must be > 0";
        }
        return false;
    }
    if (plan.aExitStartSec < 0.0 || plan.bEntryStartSec < 0.0) {
        if (outError) {
            *outError = "a_exit_start_sec and b_entry_start_sec must be >= 0";
        }
        return false;
    }
    if (!hasExitEnd || plan.aExitEndSec <= plan.aExitStartSec) {
        plan.aExitEndSec = plan.aExitStartSec + plan.totalBars * (240.0 / plan.aBpm);
    }
    if (!hasBDrop) {
        plan.bDropSec = plan.bEntryStartSec + plan.totalBars * (240.0 / plan.bBpm);
    }

    if (plan.loopExtend.enabled) {
        if (!hasLoopDeck) {
            plan.loopExtend.deck = plan.srcDeck;
        }
        if (plan.loopExtend.deck < 1 || plan.loopExtend.deck > kMaxPlanDecks) {
            if (outError) {
                *outError = "loop_extend.deck out of range (1..4)";
            }
            return false;
        }
        if (plan.loopExtend.loopBars <= 0.0 || plan.loopExtend.loopStartSec < 0.0) {
            if (outError) {
                *outError = "loop_extend requires loop_bars > 0 and loop_start_sec >= 0";
            }
            return false;
        }
    }

    if (plan.tempoRideBack.enabled) {
        if (!hasRideDeck) {
            plan.tempoRideBack.deck = plan.dstDeck;
        }
        if (plan.tempoRideBack.deck < 1 || plan.tempoRideBack.deck > kMaxPlanDecks) {
            if (outError) {
                *outError = "tempo_ride_back.deck out of range (1..4)";
            }
            return false;
        }
        if (plan.tempoRideBack.fromBpm < kMinValidBpm ||
                plan.tempoRideBack.fromBpm > kMaxValidBpm ||
                plan.tempoRideBack.toBpm < kMinValidBpm ||
                plan.tempoRideBack.toBpm > kMaxValidBpm ||
                plan.tempoRideBack.durationBars < 0.0) {
            if (outError) {
                *outError = "tempo_ride_back has invalid BPM or negative duration_bars";
            }
            return false;
        }
    }

    plan.endBar = plan.totalBars;
    if (plan.tempoRideBack.enabled) {
        const double rideEnd = plan.tempoRideBack.startBar + plan.tempoRideBack.durationBars;
        if (rideEnd > plan.endBar) {
            plan.endBar = rideEnd;
        }
    }
    for (int i = 0; i < plan.curveCount; ++i) {
        const CompiledCurve& c = plan.curves[i];
        if (c.pointCount > 0) {
            const double lastBar = c.points[c.pointCount - 1].bar;
            if (lastBar > plan.endBar) {
                plan.endBar = lastBar;
            }
        }
    }

    plan.valid = true;
    *outPlan = plan;
    return true;
}

// ============================================================================
// AiAutomixPlanCore (lock-free, real-time-safe live plan executor)
// ============================================================================

AiAutomixPlanCore::AiAutomixPlanCore(IAiDeckControlBackend* pBackend) noexcept
        : m_pBackend(pBackend) {
    for (auto& mask : m_publishedOverrideMask) {
        mask.store(0, std::memory_order_relaxed);
    }
}

void AiAutomixPlanCore::publishPlan(const CompiledPlan& plan) noexcept {
    CompiledPlan stamped = plan;
    stamped.generation = ++m_nextGeneration;
    m_slots[m_writerIdx] = stamped;
    // Clear any stale commands from a previous plan before publishing the new one
    m_pendingCancel.store(false, std::memory_order_release);
    m_pendingTrigger.store(false, std::memory_order_release);
    m_pendingValidPlan.store(stamped.valid, std::memory_order_release);
    const int prev = m_middleIdx.exchange(m_writerIdx | kDirtyBit, std::memory_order_acq_rel);
    m_writerIdx = prev & kSlotMask;
}

void AiAutomixPlanCore::requestCancel() noexcept {
    m_pendingValidPlan.store(false, std::memory_order_release);
    m_pendingTrigger.store(false, std::memory_order_release);
    m_pendingCancel.store(true, std::memory_order_release);
}

bool AiAutomixPlanCore::requestTriggerNow(bool immediate) noexcept {
    const PlanState st = state();
    const bool hasPending = m_pendingValidPlan.load(std::memory_order_acquire);
    if (st != PlanState::Armed && !hasPending) {
        return false;
    }
    m_triggerImmediate.store(immediate, std::memory_order_release);
    m_pendingTrigger.store(true, std::memory_order_release);
    return true;
}

bool AiAutomixPlanCore::isParamOverridden(int deck, PlanParam param) const noexcept {
    if (deck < 1 || deck > kMaxPlanDecks) {
        return false;
    }
    const uint32_t bit = 1u << static_cast<uint32_t>(param);
    return (m_publishedOverrideMask[deck - 1].load(std::memory_order_acquire) & bit) != 0;
}

bool AiAutomixPlanCore::isRateOverridden(int deck) const noexcept {
    if (deck < 1 || deck > kMaxPlanDecks) {
        return false;
    }
    constexpr uint32_t kRateBit = 1u << static_cast<uint32_t>(PlanParam::Count);
    return (m_publishedOverrideMask[deck - 1].load(std::memory_order_acquire) & kRateBit) != 0;
}

uint32_t AiAutomixPlanCore::overriddenMask(int deck) const noexcept {
    if (deck < 1 || deck > kMaxPlanDecks) {
        return 0;
    }
    return m_publishedOverrideMask[deck - 1].load(std::memory_order_acquire);
}

void AiAutomixPlanCore::resetTrackingState() noexcept {
    m_clockLeader = ClockLeader::SrcDeck;
    m_currentBar = 0.0;
    m_handoverBar = 0.0;
    m_handoverDstSec = 0.0;
    m_dstPreCued = false;
    m_loopTriggered = false;
    for (int d = 0; d < kMaxPlanDecks; ++d) {
        m_fxEnabledByUs[d] = false;
        m_hasWrittenRate[d] = false;
        m_lastWrittenRate[d] = 1.0;
        m_overriddenRate[d] = false;
        for (int p = 0; p < static_cast<int>(PlanParam::Count); ++p) {
            m_hasWritten[d][p] = false;
            m_lastWritten[d][p] = 0.0;
            m_overridden[d][p] = false;
        }
    }
}

void AiAutomixPlanCore::publishTelemetry() noexcept {
    m_publishedState.store(static_cast<uint8_t>(m_state), std::memory_order_release);
    m_publishedBar.store(m_currentBar, std::memory_order_release);
    m_publishedLoopTriggered.store(m_loopTriggered, std::memory_order_release);
    for (int d = 0; d < kMaxPlanDecks; ++d) {
        uint32_t mask = 0;
        for (int p = 0; p < static_cast<int>(PlanParam::Count); ++p) {
            if (m_overridden[d][p]) {
                mask |= (1u << static_cast<uint32_t>(p));
            }
        }
        if (m_overriddenRate[d]) {
            mask |= (1u << static_cast<uint32_t>(PlanParam::Count));
        }
        m_publishedOverrideMask[d].store(mask, std::memory_order_release);
    }
}

void AiAutomixPlanCore::consumePendingPlan() noexcept {
    if ((m_middleIdx.load(std::memory_order_acquire) & kDirtyBit) == 0) {
        return;
    }
    const int next = m_middleIdx.exchange(m_readerIdx, std::memory_order_acq_rel);
    m_readerIdx = next & kSlotMask;

    const CompiledPlan& plan = m_slots[m_readerIdx];
    resetTrackingState();
    m_pendingValidPlan.store(false, std::memory_order_release);

    if (plan.valid) {
        m_state = PlanState::Armed;
    } else {
        m_state = PlanState::Idle;
    }
}

void AiAutomixPlanCore::releaseLoopButtonIfPulsed() noexcept {
    if (m_loopPulsePendingRelease && m_pBackend && m_loopPulseDeck >= 1) {
        m_pBackend->pulseBeatLoopActivate(m_loopPulseDeck, false);
        m_loopPulsePendingRelease = false;
        m_loopPulseDeck = 0;
    }
}

void AiAutomixPlanCore::handleCancelInAudioThread() noexcept {
    const CompiledPlan& plan = m_slots[m_readerIdx];
    if (m_pBackend && plan.valid) {
        // Disengage any sample-accurate link immediately
        m_pBackend->setAiDeckLink(plan.dstDeck, false, 0, 0.0);

        // Clean up FX routing we enabled (if not human-overridden)
        for (int d = 0; d < kMaxPlanDecks; ++d) {
            if (m_fxEnabledByUs[d] &&
                    !m_overridden[d][static_cast<int>(PlanParam::FxWet)]) {
                m_pBackend->setFxDeckEnable(d + 1, false);
                m_fxEnabledByUs[d] = false;
            }
        }

        // SAFETY GUARANTEE: NEVER leave a live playing deck muted or paused!
        // If exactly one deck is playing and we had faded its volume below 0.25
        // (and the DJ did not override volume), restore it cleanly to unity.
        const bool srcPlaying = m_pBackend->isDeckPlaying(plan.srcDeck);
        const bool dstPlaying = m_pBackend->isDeckPlaying(plan.dstDeck);
        const int srcIdx = plan.srcDeck - 1;
        const int dstIdx = plan.dstDeck - 1;
        constexpr int kVolIdx = static_cast<int>(PlanParam::Volume);

        if (srcPlaying && !dstPlaying) {
            if (m_hasWritten[srcIdx][kVolIdx] && !m_overridden[srcIdx][kVolIdx] &&
                    m_pBackend->getParam(plan.srcDeck, PlanParam::Volume) < 0.25) {
                m_pBackend->setParam(plan.srcDeck, PlanParam::Volume, 1.0);
            }
        } else if (dstPlaying && !srcPlaying) {
            if (m_hasWritten[dstIdx][kVolIdx] && !m_overridden[dstIdx][kVolIdx] &&
                    m_pBackend->getParam(plan.dstDeck, PlanParam::Volume) < 0.25) {
                m_pBackend->setParam(plan.dstDeck, PlanParam::Volume, 1.0);
            }
        } else if (srcPlaying && dstPlaying) {
            // If BOTH are playing and BOTH were ducked near silence by automation,
            // lift src_deck back to audible so the dancefloor never goes silent.
            const double srcVol = m_pBackend->getParam(plan.srcDeck, PlanParam::Volume);
            const double dstVol = m_pBackend->getParam(plan.dstDeck, PlanParam::Volume);
            if (srcVol < 0.15 && dstVol < 0.15 && !m_overridden[srcIdx][kVolIdx]) {
                m_pBackend->setParam(plan.srcDeck, PlanParam::Volume, 1.0);
            }
        }
    }

    m_state = PlanState::Cancelled;
}

void AiAutomixPlanCore::handleTriggerNowInAudioThread(const CompiledPlan& plan) noexcept {
    if (!m_pBackend || m_state != PlanState::Armed) {
        return;
    }
    const double srcDur = m_pBackend->getDeckDurationSec(plan.srcDeck);
    if (srcDur <= 0.0) {
        return;
    }
    const double srcBarSec = 240.0 / plan.aBpm;
    const double srcPosSec = m_pBackend->getDeckPositionSec(plan.srcDeck);
    const bool immediate = m_triggerImmediate.load(std::memory_order_acquire);

    if (immediate) {
        m_pBackend->seekDeckExactSec(plan.srcDeck, std::clamp(plan.aExitStartSec, 0.0, srcDur));
        if (!m_pBackend->isDeckPlaying(plan.srcDeck)) {
            m_pBackend->setDeckPlay(plan.srcDeck, true);
        }
        return;
    }

    const double leadInSec = std::max(0.0, plan.aExitStartSec - srcBarSec);
    // If src_deck is already inside the 1-bar countdown window before a_exit_start_sec,
    // let it cross naturally at the next downbeat rather than seeking backward.
    if (srcPosSec < leadInSec || srcPosSec > plan.aExitEndSec) {
        m_pBackend->seekDeckExactSec(plan.srcDeck, std::clamp(leadInSec, 0.0, srcDur));
    }
    if (!m_pBackend->isDeckPlaying(plan.srcDeck)) {
        m_pBackend->setDeckPlay(plan.srcDeck, true);
    }
}

void AiAutomixPlanCore::preCueDestinationDeck(const CompiledPlan& plan) noexcept {
    if (!m_pBackend || m_dstPreCued) {
        return;
    }
    const double dstDur = m_pBackend->getDeckDurationSec(plan.dstDeck);
    if (dstDur <= 0.0) {
        return; // Track B is still loading into dst_deck
    }

    // Ensure dst_deck is paused while pre-cueing so CachingReader buffers b_entry_start_sec
    if (m_pBackend->isDeckPlaying(plan.dstDeck)) {
        m_pBackend->setDeckPlay(plan.dstDeck, false);
    }

    const double clampedEntry = std::clamp(plan.bEntryStartSec, 0.0, dstDur);
    m_pBackend->seekDeckExactSec(plan.dstDeck, clampedEntry);
    m_pBackend->setDeckKeylock(plan.dstDeck, true);

    const double dstRatio = std::clamp(plan.syncBpm / plan.bBpm, 0.25, 4.0);
    m_pBackend->setDeckRateRatio(plan.dstDeck, dstRatio);
    m_hasWrittenRate[plan.dstDeck - 1] = true;
    m_lastWrittenRate[plan.dstDeck - 1] = dstRatio;

    // Match src_deck rate to sync_bpm only if sync_bpm differs from a_bpm
    if (std::abs(plan.syncBpm - plan.aBpm) > 0.01) {
        m_pBackend->setDeckKeylock(plan.srcDeck, true);
        const double srcRatio = std::clamp(plan.syncBpm / plan.aBpm, 0.25, 4.0);
        m_pBackend->setDeckRateRatio(plan.srcDeck, srcRatio);
        m_hasWrittenRate[plan.srcDeck - 1] = true;
        m_lastWrittenRate[plan.srcDeck - 1] = srcRatio;
    }

    // Pre-apply bar-0 curve values to dst_deck ONLY so it starts pop-free (e.g. volume=0, eq_low=0)
    evaluateAndApplyCurves(plan, 0.0, /*dstOnly=*/true);
    m_dstPreCued = true;
}

void AiAutomixPlanCore::triggerTransitionStart(
        const CompiledPlan& plan,
        double srcPosSec) noexcept {
    if (!m_pBackend) {
        return;
    }
    const double dstDur = m_pBackend->getDeckDurationSec(plan.dstDeck);
    if (dstDur <= 0.0) {
        return; // Cannot start dst_deck until Track B is loaded
    }

    // Compute exact beat-aligned start position in Track B accounting for any
    // sub-buffer overshoot past a_exit_start_sec.
    const double overshootSec = std::max(0.0, srcPosSec - plan.aExitStartSec);
    const double bTargetSec = std::clamp(
            plan.bEntryStartSec + overshootSec * (plan.aBpm / plan.bBpm),
            0.0,
            dstDur);

    m_pBackend->setDeckKeylock(plan.dstDeck, true);
    const double dstRatio = std::clamp(plan.syncBpm / plan.bBpm, 0.25, 4.0);
    if (!m_overriddenRate[plan.dstDeck - 1]) {
        m_pBackend->setDeckRateRatio(plan.dstDeck, dstRatio);
        m_hasWrittenRate[plan.dstDeck - 1] = true;
        m_lastWrittenRate[plan.dstDeck - 1] = dstRatio;
    }

    // Zero-dropout exact frame alignment right before EngineMixer::processChannels()
    m_pBackend->seekDeckExactSec(plan.dstDeck, bTargetSec);
    m_pBackend->setDeckPlay(plan.dstDeck, true);

    m_currentBar = overshootSec / (240.0 / plan.aBpm);
    m_clockLeader = ClockLeader::SrcDeck;
    m_state = PlanState::Active;

    // Apply initial curves immediately on the trigger callback
    evaluateAndApplyCurves(plan, m_currentBar, /*dstOnly=*/false);
}

void AiAutomixPlanCore::handClockToDstDeck(
        const CompiledPlan& plan,
        double currentBar) noexcept {
    if (!m_pBackend || m_clockLeader == ClockLeader::DstDeck) {
        return;
    }
    m_clockLeader = ClockLeader::DstDeck;
    m_handoverBar = currentBar;
    m_handoverDstSec = m_pBackend->getDeckPositionSec(plan.dstDeck);
}

void AiAutomixPlanCore::maybeTriggerOutroLoop(const CompiledPlan& plan) noexcept {
    if (!m_pBackend || !plan.loopExtend.enabled || m_loopTriggered) {
        return;
    }
    const int loopDeck = plan.loopExtend.deck;
    const double posSec = m_pBackend->getDeckPositionSec(loopDeck);
    if (posSec >= plan.loopExtend.loopStartSec) {
        const double beats = plan.loopExtend.loopBars * 4.0;
        m_pBackend->setBeatLoopSizeBeats(loopDeck, beats);
        if (!m_pBackend->isLoopEnabled(loopDeck)) {
            m_pBackend->pulseBeatLoopActivate(loopDeck, true);
            m_loopPulsePendingRelease = true;
            m_loopPulseDeck = loopDeck;
        }
        m_loopTriggered = true;

        // If src_deck is now looping, hand clock leadership to dst_deck (once active)
        // so loop wrap-arounds on src_deck never rewind m_currentBar!
        if (loopDeck == plan.srcDeck && m_state == PlanState::Active &&
                m_pBackend->isDeckPlaying(plan.dstDeck)) {
            handClockToDstDeck(plan, m_currentBar);
        }
    }
}

void AiAutomixPlanCore::evaluateAndApplyCurves(
        const CompiledPlan& plan,
        double bar,
        bool dstOnly) noexcept {
    if (!m_pBackend) {
        return;
    }
    for (int i = 0; i < plan.curveCount; ++i) {
        const CompiledCurve& curve = plan.curves[i];
        if (dstOnly && curve.deck != plan.dstDeck) {
            continue;
        }
        if (curve.deck < 1 || curve.deck > kMaxPlanDecks) {
            continue;
        }
        const int dIdx = curve.deck - 1;
        const int pIdx = static_cast<int>(curve.param);
        if (m_overridden[dIdx][pIdx]) {
            continue; // DJ ALWAYS wins once overridden
        }

        // Human Override Detection: compare current live control against our last written value
        if (m_hasWritten[dIdx][pIdx]) {
            const double liveVal = m_pBackend->getParam(curve.deck, curve.param);
            if (std::abs(liveVal - m_lastWritten[dIdx][pIdx]) > kHumanOverrideThreshold) {
                m_overridden[dIdx][pIdx] = true;
                continue;
            }
        }

        const double targetVal = evaluateCurve(curve, bar);
        if (!m_hasWritten[dIdx][pIdx] ||
                std::abs(targetVal - m_lastWritten[dIdx][pIdx]) > kWriteEpsilon) {
            m_pBackend->setParam(curve.deck, curve.param, targetVal);
            m_lastWritten[dIdx][pIdx] = targetVal;
            m_hasWritten[dIdx][pIdx] = true;

            if (curve.param == PlanParam::FxWet) {
                const bool wantEnable = (targetVal > 0.001);
                m_pBackend->setFxDeckEnable(curve.deck, wantEnable);
                m_fxEnabledByUs[dIdx] = wantEnable;
            }
        }
    }
}

void AiAutomixPlanCore::evaluateAndApplyRideBack(
        const CompiledPlan& plan,
        double bar) noexcept {
    if (!m_pBackend || !plan.tempoRideBack.enabled) {
        return;
    }
    const CompiledTempoRideBack& rb = plan.tempoRideBack;
    if (bar < rb.startBar) {
        return;
    }
    const int dIdx = rb.deck - 1;
    if (dIdx < 0 || dIdx >= kMaxPlanDecks || m_overriddenRate[dIdx]) {
        return;
    }

    // Human Override Detection on tempo/pitch fader
    if (m_hasWrittenRate[dIdx]) {
        const double liveRatio = m_pBackend->getDeckRateRatio(rb.deck);
        if (std::abs(liveRatio - m_lastWrittenRate[dIdx]) > kRateRatioOverrideThreshold) {
            m_overriddenRate[dIdx] = true;
            return;
        }
    }

    const double nativeBpm = (rb.deck == plan.dstDeck) ? plan.bBpm : plan.aBpm;
    const double targetRatio = computeRideBackRateRatio(rb, nativeBpm, bar);
    if (!m_hasWrittenRate[dIdx] ||
            std::abs(targetRatio - m_lastWrittenRate[dIdx]) > kWriteEpsilon) {
        m_pBackend->setDeckRateRatio(rb.deck, targetRatio);
        m_lastWrittenRate[dIdx] = targetRatio;
        m_hasWrittenRate[dIdx] = true;
    }
}

void AiAutomixPlanCore::processTick() noexcept {
    if (!m_pBackend) {
        return;
    }

    // 1. Release momentary pushbutton pulse from previous callback
    releaseLoopButtonIfPulsed();

    // 2. Consume any newly published CompiledPlan from wait-free triple buffer
    consumePendingPlan();

    // 3. Handle lock-free cancel request
    if (m_pendingCancel.exchange(false, std::memory_order_acq_rel)) {
        handleCancelInAudioThread();
        publishTelemetry();
        return;
    }

    const CompiledPlan& plan = m_slots[m_readerIdx];
    if (!plan.valid || m_state == PlanState::Idle ||
            m_state == PlanState::Completed || m_state == PlanState::Cancelled) {
        publishTelemetry();
        return;
    }

    // 4. Handle lock-free trigger_now request
    if (m_pendingTrigger.exchange(false, std::memory_order_acq_rel)) {
        handleTriggerNowInAudioThread(plan);
    }

    const double srcBarSec = 240.0 / plan.aBpm;
    const double dstBarSec = 240.0 / plan.bBpm;

    if (m_state == PlanState::Armed) {
        preCueDestinationDeck(plan);

        const double srcPosSec = m_pBackend->getDeckPositionSec(plan.srcDeck);
        const bool srcPlaying = m_pBackend->isDeckPlaying(plan.srcDeck);
        m_currentBar = (srcPosSec - plan.aExitStartSec) / srcBarSec;

        if (plan.loopExtend.enabled && plan.loopExtend.loopStartSec < plan.aExitStartSec) {
            maybeTriggerOutroLoop(plan);
        }

        const double triggerWindowEnd = plan.aExitEndSec + 4.0 * srcBarSec;
        if (srcPlaying && srcPosSec >= plan.aExitStartSec && srcPosSec < triggerWindowEnd) {
            triggerTransitionStart(plan, srcPosSec);
        }
    } else if (m_state == PlanState::Active) {
        const bool srcPlaying = m_pBackend->isDeckPlaying(plan.srcDeck);
        const bool dstPlaying = m_pBackend->isDeckPlaying(plan.dstDeck);

        if (m_clockLeader == ClockLeader::SrcDeck) {
            if (srcPlaying) {
                const double srcPosSec = m_pBackend->getDeckPositionSec(plan.srcDeck);
                m_currentBar = (srcPosSec - plan.aExitStartSec) / srcBarSec;
            } else if (dstPlaying) {
                handClockToDstDeck(plan, m_currentBar);
            }
        }
        if (m_clockLeader == ClockLeader::DstDeck && dstPlaying) {
            const double dstPosSec = m_pBackend->getDeckPositionSec(plan.dstDeck);
            m_currentBar = m_handoverBar + (dstPosSec - m_handoverDstSec) / dstBarSec;
        }

        maybeTriggerOutroLoop(plan);
        evaluateAndApplyCurves(plan, m_currentBar, /*dstOnly=*/false);
        evaluateAndApplyRideBack(plan, m_currentBar);

        if (m_currentBar >= plan.totalBars) {
            // Ensure final endpoints at total_bars are hit cleanly
            evaluateAndApplyCurves(plan, plan.totalBars, /*dstOnly=*/false);

            // Seamlessly hand clock leadership to dst_deck for tempo_ride_back
            handClockToDstDeck(plan, m_currentBar);

            // Clean up src_deck loop/transport only if src_deck has faded completely out
            // and was not overridden by the DJ
            const int srcIdx = plan.srcDeck - 1;
            constexpr int kVolIdx = static_cast<int>(PlanParam::Volume);
            if (m_loopTriggered && plan.loopExtend.deck == plan.srcDeck &&
                    !m_overridden[srcIdx][kVolIdx] &&
                    m_pBackend->getParam(plan.srcDeck, PlanParam::Volume) <= 0.02) {
                if (m_pBackend->isLoopEnabled(plan.srcDeck)) {
                    m_pBackend->pulseBeatLoopActivate(plan.srcDeck, true);
                    m_loopPulsePendingRelease = true;
                    m_loopPulseDeck = plan.srcDeck;
                }
                m_pBackend->setDeckPlay(plan.srcDeck, false);
            }

            if (m_currentBar < plan.endBar) {
                m_state = PlanState::RideBack;
            } else {
                evaluateAndApplyRideBack(plan, plan.endBar);
                m_state = PlanState::Completed;
            }
        }
    } else if (m_state == PlanState::RideBack) {
        if (m_pBackend->isDeckPlaying(plan.dstDeck)) {
            const double dstPosSec = m_pBackend->getDeckPositionSec(plan.dstDeck);
            m_currentBar = m_handoverBar + (dstPosSec - m_handoverDstSec) / dstBarSec;
        }

        evaluateAndApplyCurves(plan, m_currentBar, /*dstOnly=*/false);
        evaluateAndApplyRideBack(plan, m_currentBar);

        if (m_currentBar >= plan.endBar) {
            evaluateAndApplyCurves(plan, plan.endBar, /*dstOnly=*/false);
            evaluateAndApplyRideBack(plan, plan.endBar);
            m_state = PlanState::Completed;
        }
    }

    publishTelemetry();
}

} // namespace mixxx::ai

#ifndef AI_AUTOMIX_PLAN_STANDALONE

// ============================================================================
// Mixxx ControlProxy / EngineBuffer Backend + AiAutomixPlanControl
// ============================================================================

class AiAutomixPlanControl::MixxxDeckBackend final : public mixxx::ai::IAiDeckControlBackend {
  public:
    explicit MixxxDeckBackend(EngineMixer* pMixer)
            : m_pMixer(pMixer) {
    }

    void bindControls(QObject* pParent) {
        constexpr ControlFlags kFlags = ControlFlag::NoWarnIfMissing;
        m_pFxMix = std::make_unique<ControlProxy>(
                QStringLiteral("[EffectRack1_EffectUnit1]"),
                QStringLiteral("mix"),
                pParent,
                kFlags);

        for (int i = 0; i < mixxx::ai::kMaxPlanDecks; ++i) {
            const QString grp = QStringLiteral("[Channel%1]").arg(i + 1);
            const QString eqGrp = QStringLiteral("[EqualizerRack1_%1_Effect1]").arg(grp);
            const QString fxGrp = QStringLiteral("[QuickEffectRack1_%1]").arg(grp);
            const QString fxEnableKey = QStringLiteral("group_%1_enable").arg(grp);

            DeckControls& d = m_decks[i];
            d.play = std::make_unique<ControlProxy>(grp, QStringLiteral("play"), pParent, kFlags);
            d.playposition = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("playposition"), pParent, kFlags);
            d.duration = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("duration"), pParent, kFlags);
            d.volume = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("volume"), pParent, kFlags);
            d.keylock = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("keylock"), pParent, kFlags);
            d.rateRatio = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("rate_ratio"), pParent, kFlags);
            d.beatloopSize = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("beatloop_size"), pParent, kFlags);
            d.beatloopActivate = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("beatloop_activate"), pParent, kFlags);
            d.loopEnabled = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("loop_enabled"), pParent, kFlags);
            d.aiLinkActive = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("ai_link_active"), pParent, kFlags);
            d.aiLinkLeader = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("ai_link_leader"), pParent, kFlags);
            d.aiLinkOffsetSec = std::make_unique<ControlProxy>(
                    grp, QStringLiteral("ai_link_offset_sec"), pParent, kFlags);

            d.eqLow = std::make_unique<ControlProxy>(
                    eqGrp, QStringLiteral("parameter1"), pParent, kFlags);
            d.eqMid = std::make_unique<ControlProxy>(
                    eqGrp, QStringLiteral("parameter2"), pParent, kFlags);
            d.eqHigh = std::make_unique<ControlProxy>(
                    eqGrp, QStringLiteral("parameter3"), pParent, kFlags);
            d.filter = std::make_unique<ControlProxy>(
                    fxGrp, QStringLiteral("super1"), pParent, kFlags);
            d.fxEnable = std::make_unique<ControlProxy>(
                    QStringLiteral("[EffectRack1_EffectUnit1]"),
                    fxEnableKey,
                    pParent,
                    kFlags);

            m_cachedBuffers[i] = nullptr;
            if (m_pMixer) {
                EngineChannel* pChan = m_pMixer->getChannel(grp);
                if (pChan) {
                    m_cachedBuffers[i] = pChan->getEngineBuffer();
                }
            }
        }
    }

    bool isDeckPlaying(int deck) const noexcept override {
        const DeckControls* d = deckAt(deck);
        return d && d->play && d->play->valid() && d->play->toBool();
    }

    double getDeckPositionSec(int deck) const noexcept override {
        const int idx = deck - 1;
        if (idx < 0 || idx >= mixxx::ai::kMaxPlanDecks) {
            return 0.0;
        }
        // Prefer exact audio-thread EngineBuffer frame position when available
        EngineBuffer* pBuf = m_cachedBuffers[idx];
        if (pBuf) {
            const mixxx::audio::SampleRate sr = pBuf->getTrackSampleRate();
            const mixxx::audio::FramePos pos = pBuf->getExactPlayPos();
            if (sr.isValid() && pos.isValid()) {
                return pos.value() / sr.toDouble();
            }
        }
        const DeckControls& d = m_decks[idx];
        if (d.playposition && d.playposition->valid() &&
                d.duration && d.duration->valid()) {
            return d.playposition->get() * d.duration->get();
        }
        return 0.0;
    }

    double getDeckDurationSec(int deck) const noexcept override {
        const DeckControls* d = deckAt(deck);
        if (d && d->duration && d->duration->valid()) {
            return d->duration->get();
        }
        return 0.0;
    }

    double getDeckRateRatio(int deck) const noexcept override {
        const DeckControls* d = deckAt(deck);
        if (d && d->rateRatio && d->rateRatio->valid()) {
            return d->rateRatio->get();
        }
        return 1.0;
    }

    bool isLoopEnabled(int deck) const noexcept override {
        const DeckControls* d = deckAt(deck);
        return d && d->loopEnabled && d->loopEnabled->valid() && d->loopEnabled->toBool();
    }

    void setDeckPlay(int deck, bool play) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->play && d->play->valid()) {
            d->play->set(play ? 1.0 : 0.0);
        }
    }

    void seekDeckExactSec(int deck, double sec) noexcept override {
        const int idx = deck - 1;
        if (idx < 0 || idx >= mixxx::ai::kMaxPlanDecks) {
            return;
        }
        EngineBuffer* pBuf = m_cachedBuffers[idx];
        if (pBuf) {
            const mixxx::audio::SampleRate sr = pBuf->getTrackSampleRate();
            const mixxx::audio::FramePos trackEnd = pBuf->getTrackEndPosition();
            if (sr.isValid() && trackEnd.isValid() && trackEnd.value() > 0.0) {
                const double targetFrame = std::clamp(
                        sec * sr.toDouble(),
                        0.0,
                        std::max(0.0, trackEnd.value() - 64.0));
                pBuf->seekExact(mixxx::audio::FramePos(targetFrame));
                return;
            }
        }
        DeckControls& d = m_decks[idx];
        if (d.playposition && d.playposition->valid() &&
                d.duration && d.duration->valid()) {
            const double dur = d.duration->get();
            if (dur > 0.0) {
                d.playposition->set(std::clamp(sec / dur, 0.0, 0.999));
            }
        }
    }

    void setDeckKeylock(int deck, bool enabled) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->keylock && d->keylock->valid()) {
            d->keylock->set(enabled ? 1.0 : 0.0);
        }
    }

    void setDeckRateRatio(int deck, double ratio) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->rateRatio && d->rateRatio->valid()) {
            d->rateRatio->set(ratio);
        }
    }

    void setBeatLoopSizeBeats(int deck, double beats) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->beatloopSize && d->beatloopSize->valid()) {
            d->beatloopSize->set(beats);
        }
    }

    void pulseBeatLoopActivate(int deck, bool pressed) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->beatloopActivate && d->beatloopActivate->valid()) {
            d->beatloopActivate->set(pressed ? 1.0 : 0.0);
        }
    }

    void setAiDeckLink(
            int followerDeck,
            bool active,
            int leaderDeck,
            double offsetSec) noexcept override {
        DeckControls* d = deckAt(followerDeck);
        if (!d) {
            return;
        }
        if (d->aiLinkLeader && d->aiLinkLeader->valid()) {
            d->aiLinkLeader->set(static_cast<double>(leaderDeck));
        }
        if (d->aiLinkOffsetSec && d->aiLinkOffsetSec->valid()) {
            d->aiLinkOffsetSec->set(offsetSec);
        }
        if (d->aiLinkActive && d->aiLinkActive->valid()) {
            d->aiLinkActive->set(active ? 1.0 : 0.0);
        }
    }

    double getParam(int deck, mixxx::ai::PlanParam param) const noexcept override {
        const ControlProxy* p = paramProxy(deck, param);
        if (p && p->valid()) {
            return p->get();
        }
        return mixxx::ai::clampParamValue(param, 0.0);
    }

    void setParam(int deck, mixxx::ai::PlanParam param, double value) noexcept override {
        ControlProxy* p = paramProxy(deck, param);
        if (p && p->valid()) {
            p->set(value);
        }
    }

    void setFxDeckEnable(int deck, bool enabled) noexcept override {
        DeckControls* d = deckAt(deck);
        if (d && d->fxEnable && d->fxEnable->valid()) {
            d->fxEnable->set(enabled ? 1.0 : 0.0);
        }
    }

  private:
    struct DeckControls {
        std::unique_ptr<ControlProxy> play;
        std::unique_ptr<ControlProxy> playposition;
        std::unique_ptr<ControlProxy> duration;
        std::unique_ptr<ControlProxy> volume;
        std::unique_ptr<ControlProxy> keylock;
        std::unique_ptr<ControlProxy> rateRatio;
        std::unique_ptr<ControlProxy> beatloopSize;
        std::unique_ptr<ControlProxy> beatloopActivate;
        std::unique_ptr<ControlProxy> loopEnabled;
        std::unique_ptr<ControlProxy> aiLinkActive;
        std::unique_ptr<ControlProxy> aiLinkLeader;
        std::unique_ptr<ControlProxy> aiLinkOffsetSec;
        std::unique_ptr<ControlProxy> eqLow;
        std::unique_ptr<ControlProxy> eqMid;
        std::unique_ptr<ControlProxy> eqHigh;
        std::unique_ptr<ControlProxy> filter;
        std::unique_ptr<ControlProxy> fxEnable;
    };

    DeckControls* deckAt(int deck) noexcept {
        if (deck < 1 || deck > mixxx::ai::kMaxPlanDecks) {
            return nullptr;
        }
        return &m_decks[deck - 1];
    }

    const DeckControls* deckAt(int deck) const noexcept {
        if (deck < 1 || deck > mixxx::ai::kMaxPlanDecks) {
            return nullptr;
        }
        return &m_decks[deck - 1];
    }

    ControlProxy* paramProxy(int deck, mixxx::ai::PlanParam param) noexcept {
        if (param == mixxx::ai::PlanParam::FxWet) {
            return m_pFxMix.get();
        }
        DeckControls* d = deckAt(deck);
        if (!d) {
            return nullptr;
        }
        switch (param) {
        case mixxx::ai::PlanParam::Volume:
            return d->volume.get();
        case mixxx::ai::PlanParam::EqLow:
            return d->eqLow.get();
        case mixxx::ai::PlanParam::EqMid:
            return d->eqMid.get();
        case mixxx::ai::PlanParam::EqHigh:
            return d->eqHigh.get();
        case mixxx::ai::PlanParam::Filter:
            return d->filter.get();
        case mixxx::ai::PlanParam::FxWet:
        case mixxx::ai::PlanParam::Count:
        default:
            return nullptr;
        }
    }

    const ControlProxy* paramProxy(int deck, mixxx::ai::PlanParam param) const noexcept {
        return const_cast<MixxxDeckBackend*>(this)->paramProxy(deck, param);
    }

    EngineMixer* m_pMixer = nullptr;
    std::unique_ptr<ControlProxy> m_pFxMix;
    std::array<DeckControls, mixxx::ai::kMaxPlanDecks> m_decks{};
    std::array<EngineBuffer*, mixxx::ai::kMaxPlanDecks> m_cachedBuffers{};
};

AiAutomixPlanControl::AiAutomixPlanControl(
        EngineMixer* pEngineMixer,
        QObject* pParent)
        : QObject(pParent),
          m_pBackend(std::make_unique<MixxxDeckBackend>(pEngineMixer)),
          m_core(m_pBackend.get()) {
}

AiAutomixPlanControl::~AiAutomixPlanControl() = default;

void AiAutomixPlanControl::bindControls() {
    if (m_controlsBound.load(std::memory_order_acquire)) {
        return;
    }
    m_pBackend->bindControls(this);
    m_controlsBound.store(true, std::memory_order_release);
}

bool AiAutomixPlanControl::loadPlanJson(
        const QByteArray& jsonUtf8,
        mixxx::ai::CompiledPlan* outCompiled,
        QString* outError) {
    if (!m_controlsBound.load(std::memory_order_acquire)) {
        bindControls();
    }

    mixxx::ai::CompiledPlan compiled{};
    std::string err;
    const std::string_view view(jsonUtf8.constData(), static_cast<size_t>(jsonUtf8.size()));
    if (!mixxx::ai::parseTransitionPlanJson(view, &compiled, &err)) {
        if (outError) {
            *outError = QString::fromStdString(err);
        }
        return false;
    }

    m_currentPlanId = QString::fromUtf8(compiled.planId);
    m_currentSrcDeck = compiled.srcDeck;
    m_currentDstDeck = compiled.dstDeck;
    m_core.publishPlan(compiled);

    if (outCompiled) {
        *outCompiled = compiled;
    }
    return true;
}

bool AiAutomixPlanControl::triggerNow(bool immediate, QString* outError) {
    if (!m_controlsBound.load(std::memory_order_acquire)) {
        bindControls();
    }
    if (!m_core.requestTriggerNow(immediate)) {
        if (outError) {
            *outError = QStringLiteral("No transition plan is currently armed (state=%1)")
                                .arg(QString::fromLatin1(
                                        mixxx::ai::planStateToString(m_core.state())));
        }
        return false;
    }
    return true;
}

void AiAutomixPlanControl::cancel() {
    m_core.requestCancel();
}

void AiAutomixPlanControl::processAudioCallback(
        unsigned int numFrames,
        mixxx::audio::SampleRate sampleRate) noexcept {
    Q_UNUSED(numFrames);
    Q_UNUSED(sampleRate);
    if (!m_controlsBound.load(std::memory_order_acquire)) {
        return;
    }
    m_core.processTick();
}

#include "moc_aiautomixplancontrol.cpp"

#endif // !AI_AUTOMIX_PLAN_STANDALONE
