#pragma once

#include <vector>

namespace mixxx::rekordbox {
// Beats numbers its first marker as downbeat 0. Preserve every imported
// timestamp, including decoder offsets, and extrapolate only the missing
// prefix of the first bar. Negative frame positions are valid preroll beats.
inline void alignAnlzDownbeat(std::vector<double>* positions, int firstBeatNumber) {
    if (positions->size() < 2 || firstBeatNumber < 2 || firstBeatNumber > 4) {
        return;
    }
    const double interval = (*positions)[1] - (*positions)[0];
    if (interval <= 0) {
        return;
    }
    const double first = positions->front();
    std::vector<double> prefix;
    for (int n = firstBeatNumber - 1; n > 0; --n) {
        prefix.push_back(first - n * interval);
    }
    positions->insert(positions->begin(), prefix.begin(), prefix.end());
}
} // namespace mixxx::rekordbox
