// Online map matching on Valhalla's graph (map-matcher.hpp). Part of
// libsidecar-valhalla.so.
//
// An HMM in the style of Newson & Krumm, decoded online (the best state of the
// newest column is the answer, no lag):
//   states:      directed edges near the fix (meili's candidate grid, auto access)
//                at the projected point
//   emission:    distance d: d^2 / 2 sigma^2 (sigma = fix accuracy, >= 5 m)
//                heading (when moving): heading_w * (1 - cos(fix heading - edge bearing)),
//                so the two directions of a road and crossing roads separate
//                speed: driving much faster than the road's limit costs
//                (drive-121905-1: dead reckoning 20-30 m to the side zigzagged
//                between a 60 km/h road and the small road next to it)
//                class: a little for small roads (a side street parallel to the
//                road is the usual wrong match)
//   transition:  | network distance - straight distance between the fixes | / beta,
//                by a bounded Dijkstra over directed edges (no U-turn at a node,
//                hierarchy transitions followed). Short backward moves (noise while
//                slow, or matched just past the junction of a turn) are allowed
//                at their length: on the same edge, and back to its start node.
// A fix closer than min_step_m to the last one is not a new column (standing
// still). No reachable candidate, or none at all: the chain restarts (a break).
#include <algorithm>
#include <cmath>
#include <format>
#include <queue>
#include <unordered_map>
#include <unordered_set>

#include <boost/property_tree/ptree.hpp>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <valhalla/baldr/graphreader.h>
#include <valhalla/meili/candidate_search.h>
#include <valhalla/sif/autocost.h>
#pragma GCC diagnostic pop

#undef LOG_ERROR
#undef LOG_WARN
#undef LOG_INFO
#undef LOG_DEBUG
#undef LOG_TRACE
#include "../core/log.hpp"
#include "map-matcher.hpp"
#include "valhalla-router.hpp"

namespace {
namespace vb = valhalla::baldr;

constexpr auto max_states = 12; // per column, best emissions
// tuned with mmtest --sim (tools/mmtest): 3.9 km in Matsuyama and 8.6 km
// suburban, 6 seeds of a 10 m GNSS bias: 0.5 % / 0.3 % of the fixes matched off
// the route (was 0.9 / 1.4 % with beta 10, heading 4, step 5, no class prior)
constexpr auto min_step_m   = 10.0; // closer than this to the last column: no new column
constexpr auto beta_m       = 3.0;  // transition scale (the fix-to-fix distance is accurate: a GNSS error drifts slowly)
constexpr auto heading_w    = 8.0;  // emission cost of a reversed heading: 2 * heading_w
constexpr auto class_w      = 0.5;  // per road class below tertiary (unclassified / residential / service)
constexpr auto back_tol_m   = 15.0; // backward move allowed on the same edge
constexpr auto unreachable  = 1e9;
constexpr auto target_tol_m = 15.0; // target edges: up to this much farther than the point's nearest road

struct State {
    vb::GraphId edge;
    double      frac = 0; // 0..1 along the directed edge
    double      len  = 0; // edge length (m)
    LatLon      pt;
    double      dist    = 0;
    double      bearing = 0;
    double      emit    = 0;
    double      score   = 0;
};

auto to_ll(const valhalla::midgard::PointLL& p) -> LatLon {
    return {p.lat(), p.lng()};
}

struct ValhallaMatcher final : Matcher {
    boost::property_tree::ptree                          cfg;
    std::unique_ptr<vb::GraphReader>                     reader;
    std::unique_ptr<valhalla::meili::CandidateGridQuery> query;
    valhalla::sif::cost_ptr_t                            cost;
    std::vector<State>                                   col;    // current column
    std::vector<State>                                   next;   // scratch
    Fix                                                  last;   // fix of the current column
    MatchResult                                          result; // of the current column
    int                                                  breaks = 0;

    explicit ValhallaMatcher(const std::string& config) {
        cfg    = valhalla_config(config);
        reader = std::make_unique<vb::GraphReader>(cfg.get_child("mjolnir"));
        // meili's default grid cell (meili.grid.size 500: 1/500 of a level 2 tile)
        const auto cell = float(vb::TileHierarchy::levels().back().tiles.TileSize() / cfg.get<float>("meili.grid.size", 500));
        query           = std::make_unique<valhalla::meili::CandidateGridQuery>(*reader, cell, cell);
        auto costing    = valhalla::Costing();
        costing.set_type(valhalla::Costing::auto_);
        cost = valhalla::sif::CreateAutoCost(costing);
    }

    // direction of travel of a directed edge at `frac`
    auto bearing_at(const vb::DirectedEdge* const de, const vb::graph_tile_ptr& tile, const double frac) -> double {
        auto shape = tile->edgeinfo(de).shape();
        if(!de->forward()) {
            std::reverse(shape.begin(), shape.end());
        }
        auto total = 0.0;
        for(auto i = size_t(1); i < shape.size(); i += 1) {
            total += shape[i - 1].Distance(shape[i]);
        }
        auto acc = 0.0;
        for(auto i = size_t(1); i < shape.size(); i += 1) {
            acc += shape[i - 1].Distance(shape[i]);
            if(acc >= frac * total || i + 1 == shape.size()) {
                return geo::bearing_deg(to_ll(shape[i - 1]), to_ll(shape[i]));
            }
        }
        return 0;
    }

    auto emission(const Fix& fix, State& s, const vb::DirectedEdge* const de, const vb::graph_tile_ptr& tile) -> void {
        const auto sigma = std::max(fix.accuracy, 5.0);
        s.emit           = s.dist * s.dist / (2 * sigma * sigma);
        if(fix.speed > 2.0) {
            s.emit += heading_w * (1 - std::cos(geo::angle_diff_deg(fix.heading, s.bearing) * geo::deg2rad));
        }
        s.emit += class_w * std::max(0, int(de->classification()) - int(vb::RoadClass::kTertiary));
        const auto lim  = tile->edgeinfo(de).speed_limit();
        const auto kmh  = lim > 0 && lim < 255 ? double(lim) : double(de->speed());
        const auto over = fix.speed * 3.6 - (kmh * 1.3 + 15);
        if(over > 0) {
            s.emit += over / 10;
        }
    }

    auto candidates(const Fix& fix, std::vector<State>& out) -> void {
        out.clear();
        const auto radius = std::clamp(3 * fix.accuracy, 50.0, 100.0);
        const auto locs   = query->Query({fix.pos.lon, fix.pos.lat}, valhalla::Location::kVia, float(radius * radius), cost);
        for(const auto& loc : locs) {
            for(const auto& pe : loc.correlation().edges()) {
                auto       tile = vb::graph_tile_ptr();
                const auto id   = vb::GraphId(pe.graph_id());
                const auto de   = reader->directededge(id, tile);
                if(de == nullptr) {
                    continue;
                }
                auto s    = State{};
                s.edge    = id;
                s.frac    = pe.percent_along();
                s.len     = de->length();
                s.pt      = {pe.ll().lat(), pe.ll().lng()};
                s.dist    = std::sqrt(pe.distance());
                s.bearing = bearing_at(de, tile, s.frac);
                emission(fix, s, de, tile);
                out.push_back(s);
            }
        }
        std::ranges::sort(out, {}, &State::emit);
        if(out.size() > max_states) {
            out.resize(max_states);
        }
    }

    // network distances from `from` to each of `to` (unreachable if beyond `limit`)
    auto distances(const State& from, const std::vector<State>& to, const double limit, std::vector<double>& out) -> void {
        out.assign(to.size(), unreachable);
        auto left = to.size();
        for(auto j = size_t(0); j < to.size(); j += 1) {
            if(to[j].edge == from.edge) {
                const auto d = (to[j].frac - from.frac) * from.len;
                if(d >= -back_tol_m) {
                    out[j] = std::abs(d);
                    left -= 1;
                }
            }
        }
        struct Item {
            double      cost; // to the end node of `edge`
            vb::GraphId edge;
            auto        operator>(const Item& o) const -> bool {
                return cost > o.cost;
            }
        };
        auto queue = std::priority_queue<Item, std::vector<Item>, std::greater<>>();
        auto done  = std::unordered_set<uint64_t>();
        queue.push({(1 - from.frac) * from.len, from.edge});
        // just past a junction (matched ahead of the fix while slowing for a
        // turn): the turn may still be taken from the junction behind
        if(from.frac * from.len <= back_tol_m) {
            if(const auto opp = reader->GetOpposingEdgeId(from.edge); opp.is_valid()) {
                queue.push({from.frac * from.len, opp});
            }
        }
        while(!queue.empty() && left > 0) {
            const auto it = queue.top();
            queue.pop();
            if(it.cost > limit || !done.insert(it.edge.value).second) {
                continue;
            }
            auto       ptile = vb::graph_tile_ptr();
            const auto pred  = reader->directededge(it.edge, ptile);
            if(pred == nullptr) {
                continue;
            }
            // the end node and the same node on the other hierarchy levels
            auto       ntile = vb::graph_tile_ptr();
            const auto end   = pred->endnode();
            const auto node  = reader->nodeinfo(end, ntile);
            if(node == nullptr) {
                continue;
            }
            const auto expand = [&](const vb::GraphId nid, const vb::NodeInfo* const ni, const vb::graph_tile_ptr& t) {
                for(auto k = uint32_t(0); k < ni->edge_count(); k += 1) {
                    const auto  eid = vb::GraphId(nid.tileid(), nid.level(), ni->edge_index() + k);
                    const auto* de  = t->directededge(ni->edge_index() + k);
                    if(de->is_shortcut() || !cost->Allowed(de, t, eid, valhalla::sif::kDisallowShortcut)) {
                        continue;
                    }
                    if(nid == end && de->localedgeidx() == pred->opp_local_idx()) {
                        continue; // U-turn
                    }
                    for(auto j = size_t(0); j < to.size(); j += 1) {
                        if(to[j].edge == eid) {
                            const auto d = it.cost + to[j].frac * to[j].len;
                            if(out[j] >= unreachable) {
                                left -= 1;
                            }
                            out[j] = std::min(out[j], d);
                        }
                    }
                    queue.push({it.cost + de->length(), eid});
                }
            };
            expand(end, node, ntile);
            for(auto k = uint32_t(0); k < node->transition_count(); k += 1) {
                const auto tid = ntile->transition(node->transition_index() + k)->endnode();
                auto       tt  = vb::graph_tile_ptr();
                if(const auto tn = reader->nodeinfo(tid, tt); tn != nullptr) {
                    expand(tid, tn, tt);
                }
            }
        }
    }

    // road distances from the best state to the targets (MatchTargets)
    std::vector<State>  tstates; // scratch: candidate edges of the targets
    std::vector<size_t> towner;  // their target
    std::vector<double> tdist;
    auto                measure_targets(const State& from, const MatchTargets& t, MatchResult& r) -> void {
        tstates.clear();
        towner.clear();
        r.n_targets = 0;
        for(auto i = size_t(0); i < t.n && i < t.v.size(); i += 1) {
            r.targets[i]       = TargetDist{.id = t.v[i].id};
            r.n_targets        = i + 1;
            const auto pos     = t.v[i].pos;
            const auto locs    = query->Query({pos.lon, pos.lat}, valhalla::Location::kVia, float(MatchTargets::snap_m * MatchTargets::snap_m), cost);
            const auto from_n  = tstates.size();
            auto       nearest = 1e18;
            for(const auto& loc : locs) {
                for(const auto& pe : loc.correlation().edges()) {
                    auto       tile = vb::graph_tile_ptr();
                    const auto id   = vb::GraphId(pe.graph_id());
                    const auto de   = reader->directededge(id, tile);
                    if(de == nullptr) {
                        continue;
                    }
                    auto s    = State{};
                    s.edge    = id;
                    s.frac    = pe.percent_along();
                    s.len     = de->length();
                    s.pt      = {pe.ll().lat(), pe.ll().lng()};
                    s.dist    = std::sqrt(pe.distance());
                    s.bearing = bearing_at(de, tile, s.frac);
                    nearest   = std::min(nearest, s.dist);
                    tstates.push_back(s);
                    towner.push_back(i);
                }
            }
            for(auto j = from_n; j < tstates.size();) {
                if(tstates[j].dist > nearest + target_tol_m) {
                    tstates.erase(tstates.begin() + std::ptrdiff_t(j));
                    towner.erase(towner.begin() + std::ptrdiff_t(j));
                } else {
                    j += 1;
                }
            }
        }
        if(tstates.empty()) {
            return;
        }
        distances(from, tstates, t.limit_m, tdist);
        for(auto j = size_t(0); j < tstates.size(); j += 1) {
            auto& d = r.targets[towner[j]];
            if(tdist[j] <= t.limit_m && (d.road_m < 0 || tdist[j] < d.road_m)) {
                d.road_m  = tdist[j];
                d.bearing = tstates[j].bearing;
            }
        }
    }

    auto match(const Fix& fix, const MatchTargets& targets) -> MatchResult override {
        if(!fix.valid) {
            return result;
        }
        const auto gc = col.empty() ? 0.0 : geo::distance_m(last.pos, fix.pos);
        if(!col.empty() && gc < min_step_m) {
            return result; // standing still: keep the column
        }
        candidates(fix, next);
        if(next.empty()) {
            col.clear();
            breaks += !result.valid ? 0 : 1;
            result        = MatchResult{};
            result.time   = fix.time;
            result.breaks = breaks;
            last          = fix;
            return result;
        }
        auto reachable = false;
        if(!col.empty()) {
            const auto dt    = std::max(0.0, fix.time - last.time);
            const auto limit = std::max(2 * gc, 1.5 * std::max(fix.speed, last.speed) * dt) + 40;
            for(auto& s : next) {
                s.score = unreachable;
            }
            auto d = std::vector<double>();
            for(const auto& p : col) {
                distances(p, next, limit, d);
                for(auto j = size_t(0); j < next.size(); j += 1) {
                    if(d[j] < unreachable) {
                        next[j].score = std::min(next[j].score, p.score + std::abs(d[j] - gc) / beta_m + next[j].emit);
                        reachable     = true;
                    }
                }
            }
        }
        if(!reachable) {
            if(!col.empty()) {
                breaks += 1;
                LOG_DEBUG(logger, "matcher: break at {:.5f},{:.5f} (nothing reachable)", fix.pos.lat, fix.pos.lon);
            }
            for(auto& s : next) {
                s.score = s.emit;
            }
        }
        std::erase_if(next, [](const State& s) { return s.score >= unreachable; });
        std::ranges::sort(next, {}, &State::score);
        const auto base = next.front().score;
        for(auto& s : next) {
            s.score -= base;
        }
        std::swap(col, next);
        last = fix;

        const auto& b    = col.front();
        auto        tile = vb::graph_tile_ptr();
        const auto  de   = reader->directededge(b.edge, tile);
        const auto  ei   = tile->edgeinfo(de);
        result           = MatchResult{
            .valid      = true,
            .time       = fix.time,
            .fix_pos    = fix.pos,
            .pos        = b.pt,
            .bearing    = b.bearing,
            .dist_m     = b.dist,
            .edge_id    = b.edge.value,
            .way_id     = ei.wayid(),
            .road_class = int(de->classification()),
            .speed_kmh  = int(ei.speed_limit() > 0 && ei.speed_limit() < 255 ? ei.speed_limit() : de->speed()),
            .name       = {},
            .breaks     = breaks,
        };
        // a name rather than a route number ("国道196号" over "196"; as pick_names in valhalla-router.cpp)
        for(const auto& n : ei.GetNames()) {
            const auto ascii = std::ranges::all_of(n, [](const char c) { return (static_cast<unsigned char>(c) & 0x80) == 0; });
            if(result.name.empty()) {
                result.name = n;
            }
            if(!ascii) {
                result.name = n;
                break;
            }
        }
        if(targets.n > 0) {
            measure_targets(b, targets, result);
        }
        return result;
    }
};
} // namespace

extern "C" auto sidecar_valhalla_matcher(const char* const config) -> Matcher* {
    try {
        return new ValhallaMatcher(config);
    } catch(const std::exception& e) {
        LOG_ERROR(logger, "matcher: cannot open {}: {}", config, e.what());
        return nullptr;
    }
}
