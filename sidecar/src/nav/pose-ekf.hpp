#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "geo.hpp"

// EKF of the car's pose from the RCN (10 Hz, docs/protocol-spec.md §7) and the GNSS fixes
// (docs/nav-roadmap.md Phase 4, nav-decisions #38).
// - state: east / north (m, from `origin`), heading (rad, clockwise from north), the yaw_rate
//   bias (rad/s, while moving), the speed scale (true speed / speed_meter) and the yaw scale.
// - predict (push(), each RCN sample): the heading turns by yaw scale x yaw_rate - bias and
//   the position moves by speed scale x speed_meter along it. At rest (speed_meter 0) nothing
//   moves and the bias is not used: the yaw at rest is noise around 0, and its offset differs
//   from the one while moving (-0.03 vs -0.17 deg/s), so it is not estimated there either.
// - observe (each fix): the position, the speed and the course. The receiver reports them
//   late (2026-11-27, SiRF 1 Hz: the position and the speed 0.4 s behind speed_meter, the
//   course 0.7 s behind the yaw; 2026-12, ATGM336H: 0.1 s and 1.0 s), so each is compared with the state at its own time: the
//   filter goes back to the snapshot before it in the history (64 RCN samples) and runs
//   forward again with the inputs kept there, applying every kept measurement after that
//   snapshot (the earlier fixes' ones too: at 5-10 Hz a fix's course is older than the
//   previous fixes' positions). A measurement is gated once, when it is new; a replay keeps
//   that decision. Nothing depends on the fix rate. The position corrects only the position
//   and the speed scale (pos_mask): the heading, the bias and the yaw scale come from the course.
//   The GNSS speed reads 10-15% under the meter below 5 m/s: not used there.
// - speed_meter can read 2-3 km/h at rest (a known S660 quirk, the dash meter too; 2026-11-27:
//   66 s at a light, the wheel speeds 0, the GNSS still): the caller passes 0 when all wheel
//   speeds are 0 (they read 0 below about 4 km/h, which loses ~1 m at each start; the fixes
//   take it back).
// - the estimates are the car's: kept over a restart of the filter (bias, scale, gain), not
//   saved over a power cycle (the user's call: they converge again on each drive).
// Times are seconds on one clock (ticks_ns / 1e9).
struct PoseEkf {
    static constexpr auto stale_s        = 0.5;   // no RCN for this long: the filter stops (the fix alone)
    static constexpr auto max_step_s     = 0.2;   // a longer gap between samples is integrated as this
    static constexpr auto bias0_dps      = -0.17; // initial bias (2026-11-25: -0.165, 11-27: -0.17)
    static constexpr auto scale0         = 0.95;  // initial speed scale (11-25 map: 0.97, 11-27 GNSS: 0.935)
    static constexpr auto gain0          = 1.02;  // initial yaw scale (11-25 map: 1.023, 11-27: 1.03)
    static constexpr auto sigma_per_hdop = 2;     // the fix's position sigma, m per HDOP (2026-11-27 SiRF: 1.5)
    static constexpr auto reset_after    = 5;     // position fixes rejected in a row: take the next one as it is
    // after an outage the receiver's fixes can start far off and walk back (2026-12-06, log 25: out of a 7 s
    // tunnel the ATGM336H was 88 m off at HDOP 0.8 and took 12 s to come back, the dead reckoning was right).
    // For settle_s after one, a run of rejected fixes resets the position only once the fix holds still against
    // the filter (moves less than steady_m over steady_s): a wrong dead reckoning keeps its offset, a fix
    // that walks back does not
    static constexpr auto outage_s = 3.0;  // no fix for longer than this is an outage
    static constexpr auto settle_s = 30.0; // the fixes are watched this long after it
    static constexpr auto steady_s = 1.0;
    static constexpr auto steady_m = 3.0;
    // the states a position fix corrects: not the heading, the bias and the yaw scale (they come from the
    // course). The fix's error drifts over many seconds, and at 5-10 Hz (ATGM336H, 2026-12) that drift
    // pulled them (a winding drive's 60 s outages: p90 59 -> 37 m, max 211 -> 108 m)
    static constexpr auto pos_mask = std::array<double, 6>{1, 1, 0, 0, 1, 0};

    // 1 sigma; tuned on the 2026-11-27 drive with tools/poseval, checked on 11-29 (2 drives); the lags and the
    // position sigma retuned for the ATGM336H (2026-12, 3 drives at 3-5 Hz: docs/nav-roadmap.md Phase 4)
    struct Tuning {
        double lag_pos_s      = 0.1;    // the fix's position / speed are this far behind the RCN (the 1 Hz SiRF: 0.4)
        double lag_course_s   = 1.0;    // the RMC course (the 1 Hz SiRF: 0.7)
        double q_heading_deg  = 0.63;   // heading random walk per sqrt(s) (the yaw_rate's noise, 0.244 deg/s steps)
        double q_speed        = 0.05;   // distance noise, share of each step (slip, rounding)
        double q_side_m       = 0.5;    // sideways position noise per sqrt(s)
        double q_bias_dps     = 0.0005; // bias random walk per sqrt(s)
        double q_scale        = 1e-4;   // speed scale random walk per sqrt(s)
        double q_gain         = 1e-4;   // yaw scale random walk per sqrt(s)
        double r_speed_mps    = 0.5;    // the GNSS speed
        double r_course_deg   = 3;      // the GNSS course at speed, plus r_course_mps / v when slower
        double r_course_mps   = 10;     // deg x m/s
        double r_course_lag_s = 1;      // plus this x |yaw rate| (deg/s): the course lags more in quick turns (2026-11-29, winding roads)
        double gate_chi2      = 16;     // a position innovation beyond this (2 dof) is not taken
        double min_course_v   = 3;      // m/s: the course is used from here
        double min_scale_v    = 5;      // m/s: the speed is used from here
        // fewer satellites, less trust: the position (and the course) sigma x (sats_ref / sats)^sats_pow below sats_ref.
        // The HDOP does not show it: going into a tunnel (2026-12-06 log 25) the satellites fell 17 -> 3 at HDOP
        // 1.9-2.2 while the fix drifted 24 m off the road and its course 7 deg off, and the filter went along
        // (tools/poseval on the 13 ATGM336H drives: log 25's tunnel exit +31 -> +0.3 m off the road, the others'
        // outages the same; the 1 Hz SiRF (12 satellites at most) gets less of its fixes: 60 s outages p90 52 -> 60 m)
        double sats_ref    = 12; // 0: off
        double sats_pow    = 3;
        double sats_course = 1; // 1: the course too
    };
    Tuning tune;

    static constexpr auto N = 6;
    enum : int { ie,
                 in,
                 ih,
                 ib,
                 ik,
                 ig,
    };
    using Vec = std::array<double, N>;
    using Mat = std::array<Vec, N>;

    struct Snap {
        double t;
        double yaw; // input at t: raw yaw_rate, deg/s
        double v;   // input at t: speed_meter, m/s
        Vec    x;
        Mat    P;
    };
    std::array<Snap, 64> hist; // ring
    size_t               count = 0;

    // a measurement kept for the replays (the history spans 6.4 s; a fix's measurements
    // reach back lag_course_s, 64 cover more than 3 s at 10 Hz)
    struct Meas {
        double t;
        int    kind; // 0 position + speed, 1 course
        LatLon pos;
        double pos_sigma, speed, course;
        double trust = 1;     // the sigma's multiplier for the satellites (sats_factor())
        bool   taken = false; // position: passed the gate
        bool   reset = false; // position: replaced the state's position
    };
    std::array<Meas, 64> meas; // ring, in arrival order
    size_t               meas_count = 0;
    bool                 fixed      = false; // position and heading known
    LatLon               origin;
    // kept over a restart (the car's own constants): last estimates
    double bias = bias0_dps * geo::deg2rad, bias_var = std::pow(0.1 * geo::deg2rad, 2);
    double scale = scale0, scale_var = std::pow(0.03, 2);
    double gain = gain0, gain_var = std::pow(0.03, 2);

    struct Obs {
        double t; // the fix's time
        LatLon pos;
        double pos_sigma; // m
        double speed;     // m/s, < 0 = none
        double course;    // deg, < 0 = none
        int    sats = 0;  // satellites in use (GGA), 0 = unknown
    };
    struct State {
        double e, n, heading_deg, speed, sigma; // sigma: position, m (sqrt of the larger eigenvalue)
    };

    auto newest() const -> const Snap& {
        return hist[(count - 1) % hist.size()];
    }

    auto to_en(const LatLon p) const -> std::pair<double, double> {
        return {(p.lon - origin.lon) * geo::deg2rad * geo::earth_radius_m * std::cos(origin.lat * geo::deg2rad),
                (p.lat - origin.lat) * geo::deg2rad * geo::earth_radius_m};
    }
    auto to_latlon(const double e, const double n) const -> LatLon {
        return {origin.lat + n / geo::earth_radius_m * geo::rad2deg,
                origin.lon + e / (geo::earth_radius_m * std::cos(origin.lat * geo::deg2rad)) * geo::rad2deg};
    }

    // one step from (x, P) with the inputs (yaw0, v0) -> (yaw1, v1) over dt
    auto propagate(Vec& x, Mat& P, const double dt, const double yaw0, const double yaw1, const double v0, const double v1) const -> void {
        if(dt <= 0) {
            return;
        }
        auto       F      = Mat{};
        const auto moving = v0 > 0 || v1 > 0;
        for(auto i = 0; i < N; i += 1) {
            F[i][i] = 1;
        }
        auto Q = Mat{};
        if(moving) {
            const auto ym = (yaw0 + yaw1) / 2 * geo::deg2rad;
            const auto w  = x[ig] * ym - x[ib];
            const auto hm = x[ih] + w * dt / 2;
            const auto vm = (v0 + v1) / 2;
            const auto d  = x[ik] * vm * dt;
            const auto s = std::sin(hm), c = std::cos(hm);
            x[ie] += d * s;
            x[in] += d * c;
            x[ih] += w * dt;
            F[ie][ih] = d * c;
            F[ie][ib] = -d * c * dt / 2;
            F[ie][ik] = vm * dt * s;
            F[in][ih] = -d * s;
            F[in][ib] = d * s * dt / 2;
            F[in][ik] = vm * dt * c;
            F[ih][ib] = -dt;
            F[ie][ig] = d * c * ym * dt / 2;
            F[in][ig] = -d * s * ym * dt / 2;
            F[ih][ig] = ym * dt;
            // noise: the yaw (white, integrated), the distance along and the slip across
            const auto qh = std::pow(tune.q_heading_deg * geo::deg2rad, 2) * dt;
            const auto qa = std::pow(tune.q_speed * d, 2);
            const auto qs = std::pow(tune.q_side_m, 2) * dt;
            Q[ih][ih]     = qh;
            Q[ie][ie]     = qa * s * s + qs * c * c;
            Q[in][in]     = qa * c * c + qs * s * s;
            Q[ie][in]     = (qa - qs) * s * c;
            Q[in][ie]     = Q[ie][in];
            Q[ib][ib]     = std::pow(tune.q_bias_dps * geo::deg2rad, 2) * dt;
            Q[ik][ik]     = tune.q_scale * tune.q_scale * dt;
            Q[ig][ig]     = tune.q_gain * tune.q_gain * dt;
        }
        // P = F P F' + Q
        auto FP = Mat{};
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                auto a = 0.0;
                for(auto k = 0; k < N; k += 1) {
                    a += F[i][k] * P[k][j];
                }
                FP[i][j] = a;
            }
        }
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                auto a = 0.0;
                for(auto k = 0; k < N; k += 1) {
                    a += FP[i][k] * F[j][k];
                }
                P[i][j] = a + Q[i][j];
            }
        }
    }

    // a scalar measurement that corrects only the states in `mask` (the others are considered: Schmidt;
    // Joseph form, so P stays consistent with the suboptimal gain)
    static auto update1_masked(Vec& x, Mat& P, const Vec& H, const double y, const double r, const Vec& mask) -> void {
        auto PH = Vec{};
        for(auto i = 0; i < N; i += 1) {
            for(auto k = 0; k < N; k += 1) {
                PH[i] += P[i][k] * H[k];
            }
        }
        auto s = r;
        for(auto k = 0; k < N; k += 1) {
            s += H[k] * PH[k];
        }
        auto K = Vec{};
        for(auto i = 0; i < N; i += 1) {
            K[i] = PH[i] / s * mask[i];
            x[i] += K[i] * y;
        }
        // A = I - K H; P = A P A' + K r K'
        auto A = Mat{};
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                A[i][j] = (i == j ? 1 : 0) - K[i] * H[j];
            }
        }
        auto AP = Mat{};
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                for(auto k = 0; k < N; k += 1) {
                    AP[i][j] += A[i][k] * P[k][j];
                }
            }
        }
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                auto a = K[i] * r * K[j];
                for(auto k = 0; k < N; k += 1) {
                    a += AP[i][k] * A[j][k];
                }
                P[i][j] = a;
            }
        }
    }

    // a scalar measurement z = H x + noise (var r); y = the innovation
    static auto update1(Vec& x, Mat& P, const Vec& H, const double y, const double r) -> void {
        auto PH = Vec{};
        for(auto i = 0; i < N; i += 1) {
            for(auto k = 0; k < N; k += 1) {
                PH[i] += P[i][k] * H[k];
            }
        }
        auto s = r;
        for(auto k = 0; k < N; k += 1) {
            s += H[k] * PH[k];
        }
        for(auto i = 0; i < N; i += 1) {
            x[i] += PH[i] / s * y;
        }
        for(auto i = 0; i < N; i += 1) {
            for(auto j = 0; j < N; j += 1) {
                P[i][j] -= PH[i] * PH[j] / s;
            }
        }
    }

    auto reset(const double t, const double yaw, const double v) -> void {
        if(count > 0 && fixed) {
            const auto& x = newest();
            bias          = x.x[ib];
            bias_var      = x.P[ib][ib];
            scale         = x.x[ik];
            scale_var     = x.P[ik][ik];
            gain          = x.x[ig];
            gain_var      = x.P[ig][ig];
        }
        fixed      = false;
        count      = 1;
        meas_count = 0;
        run_count  = 0; // the offsets were against the old state
        hist[0]    = {t, yaw, v, {}, {}};
    }

    // one RCN sample: yaw_rate (deg/s, right +) and speed_meter (km/h)
    auto push(const double t, const double yaw_dps, const double speed_kmh) -> void {
        const auto v = speed_kmh / 3.6;
        if(count == 0 || t - newest().t > stale_s) {
            reset(t, yaw_dps, v); // the RCN stopped for a while: start over from the next fix
            return;
        }
        const auto& p = newest();
        if(t <= p.t) {
            return;
        }
        auto s = Snap{t, yaw_dps, v, p.x, p.P};
        if(fixed) {
            propagate(s.x, s.P, std::min(t - p.t, max_step_s), p.yaw, yaw_dps, p.v, v);
        }
        hist[count % hist.size()] = s;
        count += 1;
        // keep the plane small: move the origin to the car
        if(fixed && std::hypot(s.x[ie], s.x[in]) > 500) {
            const auto o        = to_latlon(s.x[ie], s.x[in]);
            const auto [de, dn] = std::pair{s.x[ie], s.x[in]};
            origin              = o;
            for(auto i = size_t(0); i < std::min(count, hist.size()); i += 1) {
                hist[i].x[ie] -= de;
                hist[i].x[in] -= dn;
            }
        }
    }

    // the fix's sigma multiplier for `sats` satellites (0 = unknown: 1)
    auto sats_factor(const int sats) const -> double {
        if(tune.sats_ref <= 0 || sats <= 0 || sats >= tune.sats_ref) {
            return 1;
        }
        return std::pow(tune.sats_ref / sats, tune.sats_pow);
    }

    // a fix; returns false if the filter could not take it (no recent RCN)
    auto observe(const Obs& o) -> bool {
        if(count == 0 || o.t - newest().t > stale_s) {
            return false;
        }
        if(last_fix_t >= 0 && o.t - last_fix_t > outage_s) {
            settle_until = o.t - tune.lag_pos_s + settle_s;
            run_count    = 0;
        }
        last_fix_t               = o.t;
        const auto moving_course = o.course >= 0 && o.speed >= tune.min_course_v;
        if(!fixed) {
            // start: needs a course (the yaw only gives the heading relative)
            if(!moving_course) {
                return true;
            }
            origin      = o.pos;
            auto& s     = hist[(count - 1) % hist.size()];
            s.x         = {0, 0, o.course * geo::deg2rad, bias, scale, gain};
            s.P         = {};
            s.P[ie][ie] = s.P[in][in] = o.pos_sigma * o.pos_sigma;
            s.P[ih][ih]               = std::pow(5 * geo::deg2rad, 2);
            s.P[ib][ib]               = bias_var;
            s.P[ik][ik]               = scale_var;
            s.P[ig][ig]               = gain_var;
            // the older snapshots are not filtered: start the history here
            hist[0]    = s;
            count      = 1;
            meas_count = 0;
            fixed      = true;
            return true;
        }
        // this fix's measurements
        const auto fresh = meas_count;
        const auto k     = sats_factor(o.sats);
        const auto add   = [&](const double t, const int kind) {
            meas[meas_count % meas.size()] = {t, kind, o.pos, o.pos_sigma * k, o.speed, o.course, kind == 1 && tune.sats_course == 0 ? 1.0 : k};
            meas_count += 1;
        };
        add(o.t - tune.lag_pos_s, 0);
        if(moving_course) {
            add(o.t - tune.lag_course_s, 1);
        }
        // the snapshot to go back to: the newest one at or before the oldest new measurement
        // (the oldest one if the history does not reach)
        auto first = meas[fresh % meas.size()].t;
        for(auto i = fresh; i < meas_count; i += 1) {
            first = std::min(first, meas[i % meas.size()].t);
        }
        const auto n = std::min(count, hist.size());
        auto       j = count - n;
        for(auto i = count - n; i < count; i += 1) {
            if(hist[i % hist.size()].t <= first) {
                j = i;
            }
        }
        auto x = hist[j % hist.size()].x;
        auto P = hist[j % hist.size()].P;
        auto t = hist[j % hist.size()].t;
        // the new measurements and the kept ones after it (the snapshot has the ones up to its time), oldest first
        auto       ms   = std::array<size_t, std::tuple_size_v<decltype(meas)>>{};
        auto       mn   = size_t(0);
        const auto kept = std::min(meas_count, meas.size());
        for(auto i = meas_count - kept; i < meas_count; i += 1) {
            if(i >= fresh || meas[i % meas.size()].t > t) {
                ms[mn] = i;
                mn += 1;
            }
        }
        std::stable_sort(ms.begin(), ms.begin() + mn, [&](const size_t a, const size_t b) {
            return meas[a % meas.size()].t < meas[b % meas.size()].t;
        });
        auto       mi    = size_t(0);
        const auto apply = [&](const size_t index, const double v_meter, const double yaw_dps) {
            auto&      m   = meas[index % meas.size()];
            const auto now = index >= fresh;
            if(m.kind == 0) {
                const auto [ze, zn] = to_en(m.pos);
                const auto r        = m.pos_sigma * m.pos_sigma;
                if(now) {
                    // gate (2 dof); a run of rejections is a jump of ours: take the fix
                    const auto ye = ze - x[ie], yn = zn - x[in];
                    const auto a = P[ie][ie] + r, b = P[ie][in], d = P[in][in] + r;
                    const auto m2 = (d * ye * ye - 2 * b * ye * yn + a * yn * yn) / (a * d - b * b);
                    if(m2 <= tune.gate_chi2) {
                        m.taken   = true;
                        rejected  = 0;
                        run_count = 0;
                    } else {
                        rejected += 1;
                        gated += 1;
                        const auto settling = m.t < settle_until;
                        if(settling) {
                            run[run_count % run.size()] = {m.t, ye, yn};
                            run_count += 1;
                        }
                        if(rejected >= reset_after && (!settling || steady(m.t, ye, yn))) {
                            m.reset   = true;
                            rejected  = 0;
                            run_count = 0;
                            resets += 1;
                        }
                    }
                }
                if(m.taken) {
                    // the position and the speed scale only: see pos_mask
                    update1_masked(x, P, Vec{1, 0, 0, 0, 0, 0}, ze - x[ie], r, pos_mask);
                    update1_masked(x, P, Vec{0, 1, 0, 0, 0, 0}, zn - x[in], r, pos_mask);
                } else if(m.reset) {
                    x[ie] = ze;
                    x[in] = zn;
                    for(auto k = 0; k < N; k += 1) {
                        P[ie][k] = P[k][ie] = P[in][k] = P[k][in] = 0;
                    }
                    P[ie][ie] = P[in][in] = r;
                }
                if(m.speed >= tune.min_scale_v && v_meter > tune.min_scale_v) {
                    update1(x, P, Vec{0, 0, 0, 0, v_meter, 0}, m.speed - x[ik] * v_meter, tune.r_speed_mps * tune.r_speed_mps);
                }
            } else {
                const auto y  = geo::angle_diff_deg(x[ih] * geo::rad2deg, m.course) * geo::deg2rad;
                const auto sd = (tune.r_course_deg + tune.r_course_mps / m.speed + tune.r_course_lag_s * std::abs(yaw_dps)) * m.trust * geo::deg2rad;
                update1(x, P, Vec{0, 0, 1, 0, 0, 0}, y, sd * sd);
            }
        };
        for(auto i = j; i < count; i += 1) {
            const auto& a = hist[i % hist.size()];
            const auto  b = i + 1 < count ? &hist[(i + 1) % hist.size()] : nullptr;
            // the measurements before the next sample (after the newest: at the newest)
            while(mi < mn && (b == nullptr || meas[ms[mi] % meas.size()].t <= b->t)) {
                const auto tm = std::max(meas[ms[mi] % meas.size()].t, t);
                if(b != nullptr && tm > a.t) {
                    const auto k   = (tm - a.t) / (b->t - a.t);
                    const auto yaw = a.yaw + (b->yaw - a.yaw) * k;
                    const auto v   = a.v + (b->v - a.v) * k;
                    propagate(x, P, std::min(tm - t, max_step_s), a.yaw, yaw, a.v, v);
                    t = tm;
                    apply(ms[mi], v, yaw);
                } else {
                    // after the newest sample: taken there, and the newest snapshot has it from now on
                    if(b == nullptr) {
                        auto& mt = meas[ms[mi] % meas.size()].t;
                        mt       = std::min(mt, a.t);
                    }
                    apply(ms[mi], a.v, a.yaw);
                }
                mi += 1;
            }
            if(b == nullptr) {
                break;
            }
            // to the next sample: from t (maybe mid-step) with the input interpolated at t
            const auto k   = b->t > a.t ? (t - a.t) / (b->t - a.t) : 0;
            const auto yaw = a.yaw + (b->yaw - a.yaw) * k;
            const auto v   = a.v + (b->v - a.v) * k;
            propagate(x, P, std::min(b->t - t, max_step_s), yaw, b->yaw, v, b->v);
            t                             = b->t;
            hist[(i + 1) % hist.size()].x = x;
            hist[(i + 1) % hist.size()].P = P;
        }
        hist[(count - 1) % hist.size()].x = x;
        hist[(count - 1) % hist.size()].P = P;
        return true;
    }

    // the pose at `t`: interpolated in the history, extrapolated up to stale_s past it
    auto at(const double t) const -> std::optional<State> {
        if(!fixed || count == 0) {
            return std::nullopt;
        }
        const auto& last = newest();
        auto        x    = last.x;
        auto        P    = last.P;
        auto        v    = last.v;
        if(t >= last.t) {
            if(t - last.t > stale_s) {
                return std::nullopt;
            }
            propagate(x, P, t - last.t, last.yaw, last.yaw, last.v, last.v);
        } else {
            const auto n = std::min(count, hist.size());
            for(auto i = size_t(1); i < n; i += 1) {
                const auto& b = hist[(count - i) % hist.size()];
                const auto& a = hist[(count - i - 1) % hist.size()];
                if(t >= a.t) {
                    const auto k = (t - a.t) / (b.t - a.t);
                    for(auto r = 0; r < N; r += 1) {
                        x[r] = a.x[r] + (b.x[r] - a.x[r]) * k;
                    }
                    P = b.P;
                    v = a.v + (b.v - a.v) * k;
                    break;
                }
            }
        }
        // the larger eigenvalue of the position block
        const auto a = P[ie][ie], b = P[ie][in], d = P[in][in];
        const auto l = (a + d) / 2 + std::sqrt((a - d) * (a - d) / 4 + b * b);
        auto       h = std::fmod(x[ih] * geo::rad2deg, 360.0);
        if(h < 0) {
            h += 360;
        }
        return State{x[ie], x[in], h, x[ik] * v, std::sqrt(std::max(l, 0.0))};
    }

    // the offset (fix - state, m) of the run of rejected fixes at `t` held within steady_m since steady_s before
    auto steady(const double t, const double ye, const double yn) const -> bool {
        const auto n = std::min(run_count, run.size());
        for(auto i = run_count; i > run_count - n; i -= 1) {
            const auto& r = run[(i - 1) % run.size()];
            if(r.t <= t - steady_s) {
                return std::hypot(ye - r.ye, yn - r.yn) <= steady_m;
            }
        }
        return false; // the run is younger than steady_s
    }

    int    rejected = 0;          // position measurements not taken in a row
    size_t gated = 0, resets = 0; // statistics
    // after an outage (settle_s)
    struct Offset {
        double t, ye, yn;
    };
    double                 last_fix_t   = -1;
    double                 settle_until = -1;
    std::array<Offset, 64> run; // ring: the rejected fixes' offsets in a row while settling
    size_t                 run_count = 0;
};
