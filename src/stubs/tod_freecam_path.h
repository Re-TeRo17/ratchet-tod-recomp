/*
 * Scripted camera path for the free camera (TOD_FREECAM_PATH, tod_freecam.cpp). Pure: no game, no clock, no file access.
 *
 * One key point per line: time_s x y z yaw_deg pitch_deg [zoom], '#' starts a comment. Times must increase.
 * zoom: 1 (or missing) = the game's field of view, 2 = everything twice as large.
 * Between points: cubic Hermite with Catmull-Rom tangents (position and angles alike), zero tangent at the first and last point
 * (ease in, ease out); before the first point and after the last one the camera holds that point.
 */
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <vector>

namespace tod_path {

struct Key { double t, v[6]; };          /* v = x, y, z, yaw_deg, pitch_deg, zoom */

enum Line { kBlank, kPoint, kPointFov, kBad };

inline Line parse_line(const char* p, Key* out)
{
    double n[7];
    int count = 0;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p || *p == '#') break;
        char* end;
        const double d = strtod(p, &end);
        if (end == p || count == 7 || !(d > -1e7 && d < 1e7)) return kBad;   /* also rejects NaN and infinity */
        if (*end && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n' && *end != '#') return kBad;
        n[count++] = d;
        p = end;
    }
    if (!count) return kBlank;
    if (count < 6 || n[0] < 0.0 || (count == 7 && !(n[6] > 0.0))) return kBad;
    out->t = n[0];
    for (int i = 0; i < 5; i++) out->v[i] = n[1 + i];
    out->v[5] = count == 7 ? n[6] : 1.0;
    return count == 7 ? kPointFov : kPoint;
}

/* Appends a point; false (nothing added) if its time does not increase. Yaw is unwrapped against the previous point, so the
 * turn between two points is always the short way round. */
inline bool add(std::vector<Key>& keys, Key k)
{
    if (!keys.empty()) {
        if (!(k.t > keys.back().t)) return false;
        k.v[3] = keys.back().v[3] + remainder(k.v[3] - keys.back().v[3], 360.0);
    }
    keys.push_back(k);
    return true;
}

/* Slope at a point between two segments of length h0, h1 and slope d0, d1: the weighted harmonic mean, 0 where the direction turns.
 * The camera then never swings past a point, however uneven the times are. */
inline double slope(double h0, double d0, double h1, double d1)
{
    if (!(d0 * d1 > 0.0)) return 0.0;
    const double w0 = 2 * h1 + h0, w1 = h1 + 2 * h0;
    return (w0 + w1) / (w0 / d0 + w1 / d1);
}

/* The pose at time t (seconds). keys must not be empty. The returned yaw is not wrapped to any range. */
inline Key sample(const std::vector<Key>& keys, double t)
{
    const size_t n = keys.size();
    Key r = t > keys.front().t ? keys.back() : keys.front();
    r.t = t;
    if (!(t > keys.front().t && t < keys.back().t)) return r;
    size_t i = 0;
    while (i + 2 < n && t >= keys[i + 1].t) ++i;
    const Key& a = keys[i];
    const Key& b = keys[i + 1];
    const double h = b.t - a.t, u = (t - a.t) / h, u2 = u * u, u3 = u2 * u;
    for (int c = 0; c < 6; c++) {
        const auto seg = [&](size_t k) { return (keys[k + 1].v[c] - keys[k].v[c]) / (keys[k + 1].t - keys[k].t); };
        const double ma = i == 0 ? 0.0 : slope(a.t - keys[i - 1].t, seg(i - 1), h, seg(i));
        const double mb = i + 2 == n ? 0.0 : slope(h, seg(i), keys[i + 2].t - b.t, seg(i + 1));
        r.v[c] = (2 * u3 - 3 * u2 + 1) * a.v[c] + (u3 - 2 * u2 + u) * h * ma
               + (-2 * u3 + 3 * u2) * b.v[c] + (u3 - u2) * h * mb;
    }
    return r;
}

}  // namespace tod_path
