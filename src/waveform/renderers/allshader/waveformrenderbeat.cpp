#include "waveform/renderers/allshader/waveformrenderbeat.h"

#include <QDomNode>
#include <algorithm>
#include <cmath>

#include "skin/legacy/skincontext.h"
#include "track/track.h"
#include "waveform/renderers/allshader/matrixforwidgetgeometry.h"
#include "waveform/renderers/waveformwidgetrenderer.h"
#include "widget/wskincolor.h"

namespace allshader {

WaveformRenderBeat::WaveformRenderBeat(WaveformWidgetRenderer* waveformWidget,
        ::WaveformRendererAbstract::PositionSource type)
        : WaveformRenderer(waveformWidget),
          m_isSlipRenderer(type == ::WaveformRendererAbstract::Slip) {
}

void WaveformRenderBeat::initializeGL() {
    WaveformRenderer::initializeGL();
    m_shader.init();
}

void WaveformRenderBeat::setup(const QDomNode& node, const SkinContext& context) {
    m_color = QColor(context.selectString(node, "BeatColor"));
    m_color = WSkinColor::getCorrectColor(m_color).toRgb();
    // RB: bar (downbeat) lines, every 4th beat counted from the first downbeat.
    QString barColor = context.selectString(node, "BarColor");
    m_barColor = barColor.isEmpty() ? QColor(0xFF, 0x16, 0x16) : QColor(barColor);
    m_barColor = WSkinColor::getCorrectColor(m_barColor).toRgb();
    QString barLineColor = context.selectString(node, "BarLineColor");
    m_barLineColor = barLineColor.isEmpty() ? QColor(0xE6, 0xE6, 0xE6) : QColor(barLineColor);
    m_barLineColor = WSkinColor::getCorrectColor(m_barLineColor).toRgb();
}

void WaveformRenderBeat::paintGL() {
    TrackPointer trackInfo = m_waveformRenderer->getTrackInfo();

    if (!trackInfo || (m_isSlipRenderer && !m_waveformRenderer->isSlipActive())) {
        return;
    }

    auto positionType = m_isSlipRenderer ? ::WaveformRendererAbstract::Slip
                                         : ::WaveformRendererAbstract::Play;

    mixxx::BeatsPointer trackBeats = trackInfo->getBeats();
    if (!trackBeats) {
        return;
    }

    int alpha = m_waveformRenderer->getBeatGridAlpha();
    if (alpha == 0) {
        return;
    }

    const float devicePixelRatio = m_waveformRenderer->getDevicePixelRatio();

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_color.setAlphaF(alpha / 100.0f);

    const double trackSamples = m_waveformRenderer->getTrackSamples();
    if (trackSamples <= 0) {
        return;
    }

    const double firstDisplayedPosition =
            m_waveformRenderer->getFirstDisplayedPosition(positionType);
    const double lastDisplayedPosition =
            m_waveformRenderer->getLastDisplayedPosition(positionType);

    const auto startPosition = mixxx::audio::FramePos::fromEngineSamplePos(
            firstDisplayedPosition * trackSamples);
    const auto endPosition = mixxx::audio::FramePos::fromEngineSamplePos(
            lastDisplayedPosition * trackSamples);

    if (!startPosition.isValid() || !endPosition.isValid()) {
        return;
    }

    const float rendererBreadth = m_waveformRenderer->getBreadth();

    const int numVerticesPerLine = 6; // 2 triangles

    // Count the number of beats in the range to reserve space in the m_vertices vector.
    // Note that we could also use
    //   int numBearsInRange = trackBeats->numBeatsInRange(startPosition, endPosition);
    // for this, but there have been reports of that method failing with a DEBUG_ASSERT.
    int numBeatsInRange = 0;
    for (auto it = trackBeats->iteratorFrom(startPosition);
            it != trackBeats->cend() && *it <= endPosition;
            ++it) {
        numBeatsInRange++;
    }

    const int reserved = numBeatsInRange * numVerticesPerLine;
    m_vertices.clear();
    m_vertices.reserve(reserved);
    m_barHaloVertices.clear();
    m_barHaloVertices.reserve(reserved);
    m_barVertices.clear();
    m_barVertices.reserve(reserved);
    m_shadowVertices.clear();
    m_shadowVertices.reserve(reserved);
    m_barCapVertices.clear();
    m_barCapVertices.reserve(reserved);
    const auto firstDownbeat = trackBeats->cfirstmarker();
    // Rekordbox 7 grid: subtle hairline + small grey triangles for beats 2/3/4;
    // bold 2px bright bar line (with dark contrast halo) + prominent vivid red
    // inward-pointing triangles flush with top & bottom edges for Beat 1 downbeats.
    const auto snapPx = [devicePixelRatio](float value) {
        return std::round(value * devicePixelRatio) / devicePixelRatio;
    };
    const float lineBreadth = m_isSlipRenderer ? rendererBreadth / 2.0f : rendererBreadth;
    const float topY = 0.0f;
    const float bottomY = std::floor(lineBreadth * devicePixelRatio) / devicePixelRatio;
    const float beatCapH = snapPx(std::clamp(lineBreadth * 0.055f, 3.5f, 5.0f));
    const float beatCapHalfW = snapPx(beatCapH * 0.80f);
    const float barCapH = snapPx(std::clamp(lineBreadth * 0.105f, 6.0f, 8.5f));
    const float barCapHalfW = snapPx(barCapH * 0.92f);
    const float beatLineW = 1.0f;
    const float barLineW = 2.0f;
    const float haloPad = 1.0f;

    for (auto it = trackBeats->iteratorFrom(startPosition);
            it != trackBeats->cend() && *it <= endPosition;
            ++it) {
        double beatPosition = it->toEngineSamplePos();
        double xBeatPoint =
                m_waveformRenderer->transformSamplePositionInRendererWorld(
                        beatPosition, positionType);

        xBeatPoint = qRound(xBeatPoint * devicePixelRatio) / devicePixelRatio;

        const float xCenter = static_cast<float>(xBeatPoint);
        const int beatIndex = it - firstDownbeat;
        const bool isBar = (((beatIndex % 4) + 4) % 4) == 0;
        if (isBar) {
            const float barLeft = snapPx(xCenter - barLineW * 0.5f);
            const float barRight = barLeft + barLineW;
            const float xc = barLeft + barLineW * 0.5f;
            m_barHaloVertices.addRectangle(
                    barLeft - haloPad, topY, barRight + haloPad, bottomY);
            m_barVertices.addRectangle(barLeft, topY, barRight, bottomY);
            m_barCapVertices.addTriangle(
                    {xc - barCapHalfW, topY}, {xc + barCapHalfW, topY}, {xc, topY + barCapH});
            m_barCapVertices.addTriangle({xc - barCapHalfW, bottomY},
                    {xc + barCapHalfW, bottomY},
                    {xc, bottomY - barCapH});
        } else {
            const float beatLeft = snapPx(xCenter - beatLineW * 0.5f);
            const float beatRight = beatLeft + beatLineW;
            const float xc = beatLeft + beatLineW * 0.5f;
            m_vertices.addRectangle(beatLeft, topY, beatRight, bottomY);
            m_shadowVertices.addTriangle(
                    {xc - beatCapHalfW, topY}, {xc + beatCapHalfW, topY}, {xc, topY + beatCapH});
            m_shadowVertices.addTriangle({xc - beatCapHalfW, bottomY},
                    {xc + beatCapHalfW, bottomY},
                    {xc, bottomY - beatCapH});
        }
    }

    const int positionLocation = m_shader.positionLocation();
    const int matrixLocation = m_shader.matrixLocation();
    const int colorLocation = m_shader.colorLocation();

    m_shader.bind();
    m_shader.enableAttributeArray(positionLocation);

    const QMatrix4x4 matrix = matrixForWidgetGeometry(m_waveformRenderer, false);
    m_shader.setUniformValue(matrixLocation, matrix);

    const auto draw = [&](const VertexData& vertices, QColor color) {
        if (vertices.size() == 0) {
            return;
        }
        m_shader.setAttributeArray(positionLocation, GL_FLOAT, vertices.constData(), 2);
        m_shader.setUniformValue(colorLocation, color);
        glDrawArrays(GL_TRIANGLES, 0, vertices.size());
    };
    const float a = std::min(1.0f, alpha / 100.0f);
    QColor beatLine = m_color;
    beatLine.setAlphaF(a * 0.85f);
    QColor beatCap = m_color.lighter(145);
    beatCap.setAlphaF(std::min(1.0f, a + 0.25f));
    QColor barHalo(0, 0, 0, 175);
    QColor barLine = m_barLineColor;
    barLine.setAlphaF(1.0f);
    QColor barCap = m_barColor;
    barCap.setAlphaF(1.0f);
    draw(m_vertices, beatLine);
    draw(m_shadowVertices, beatCap);
    draw(m_barHaloVertices, barHalo);
    draw(m_barVertices, barLine);
    draw(m_barCapVertices, barCap);

    m_shader.disableAttributeArray(positionLocation);
    m_shader.release();
}

} // namespace allshader
