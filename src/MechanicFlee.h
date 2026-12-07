/*
 * mod-boss-mechanics: the flee rule for a chased player (Dire Maul BM-D2; HANDOFF §3.11, FACTS-FRAMEWORK F60). A Zone
 * anchored on a chaser with `Flee(spec)` (MechanicRef::Flee) makes its eligible bot a runner: instead of stepping out
 * of the circle (the hunt shape, which a chaser faster than the runner always closes), the bot runs legs the planner
 * below picks, and the view gives it a small region at the leg's end (BotTaskRole::Runner). The runner never holds
 * while a chaser closes in, routes past blockers (pillars: a leg that puts one between it and the chaser makes the
 * chaser go round), and keeps toward a set of units (the group's ranged, so the controls reach). Several flee zones on
 * one runner (Kromcrush's squad, one circle per member) are one plan with every anchor a chaser.
 *
 * No AzerothCore includes: tests/dm_bmd2_test.cpp compiles it with the host compiler. MechanicBotFlee.cpp is the glue
 * (positions, speeds, the toward set, the bot's own walk, the hazard and bounds checks).
 *
 * Score of a leg end p (higher is better; R the runner, C each chaser, T the toward set's center):
 *   gap      min over moving chasers of (Dc(p) - vc * |p - R| / vr): yards the chaser still has to cover when the
 *            runner gets there; Dc is the chaser's way to p, round a blocker the straight line crosses (Detour). A
 *            controlled chaser (stunned, rooted) counts its way at kHeldSpeedFactor of its speed.
 *   pass     -kPassWeight per yard the leg brings the runner closer to a chaser than it is now (no running past him).
 *   toward   -kTowardWeight per yard p lies beyond farYd from T, -kNearWeight per yard inside nearYd (do not drag
 *            him into the ranged pile).
 *   room     -kCornerWeight per blocked look-ahead point (p + 0.6 leg straight on and at +-45 degrees out of bounds or
 *            in a blocker): a leg into a corner or against a wall ends the run.
 *   turn     -kTurnWeight per radian between the leg and the current walk (no zig-zag).
 * Candidates: 24 bearings at legYd and at legYd / 2, and round each blocker within kBlockerReachYd of the runner (its
 * sides and its back from the chaser at r + kBlockerSideYd). A leg end inside a blocker or whose straight leg crosses
 * one is out. The current walk's end is kept (`current`) while the runner is more than advanceYd from it and its score
 * is within kKeepSlack of the best, so the bot does not re-plan every view.
 */

#ifndef MOD_BOSS_MECHANICS_MECHANIC_FLEE_H
#define MOD_BOSS_MECHANICS_MECHANIC_FLEE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace BossMechanics::Flee
{
    struct Vec2
    {
        float x = 0.f;
        float y = 0.f;
    };

    inline float Dist(Vec2 a, Vec2 b)
    {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
    }

    // A pillar or block to run round: a circle on the floor (a long block: several circles).
    struct Blocker
    {
        float x = 0.f;
        float y = 0.f;
        float r = 1.f;
    };

    // The toward set's roles (the Registry's Role bits: Tank 1, Healer 2, Damage 4, Melee 8, Ranged 16).
    constexpr std::uint8_t kTowardTank = 1;
    constexpr std::uint8_t kTowardHealer = 2;
    constexpr std::uint8_t kTowardMelee = 8;
    constexpr std::uint8_t kTowardRanged = 16;

    struct Spec
    {
        std::vector<Blocker> blockers;
        std::vector<std::uint64_t> toward;      // raw guids of units to keep near (besides the roles)
        std::uint8_t towardRoles = kTowardRanged;   // group members of these roles (0: none)
        float legYd = 10.f;                     // each leg's length
        float advanceYd = 3.f;                  // within this of the leg's end, the next leg starts
        float nearYd = 6.f;                     // keep at least this far from the toward center...
        float farYd = 20.f;                     // ...and within this of it
        float restYd = 0.f;                     // every chaser held (controlled) and farther than this: stand (0: never)
        float regionYd = 2.f;                   // the region at the leg's end
        bool tankStays = false;                 // a tank runner (the chaser's victim before the chase) does not run

        Spec& Blockers(std::vector<Blocker> b)
        {
            blockers = std::move(b);
            return *this;
        }
        Spec& Toward(std::vector<std::uint64_t> guids, std::uint8_t roles = 0)
        {
            toward = std::move(guids);
            towardRoles = roles;
            return *this;
        }
        Spec& TowardRoles(std::uint8_t roles)
        {
            towardRoles = roles;
            return *this;
        }
        Spec& Leg(float yd)
        {
            legYd = yd;
            return *this;
        }
        Spec& Band(float nearYd_, float farYd_)
        {
            nearYd = nearYd_;
            farYd = farYd_;
            return *this;
        }
        Spec& Rest(float yd)
        {
            restYd = yd;
            return *this;
        }
        Spec& TankStays(bool on = true)
        {
            tankStays = on;
            return *this;
        }
    };

    struct Chaser
    {
        Vec2 pos;
        float speed = 7.f;      // yd/s, its run speed now (Ferocity included)
        bool held = false;      // stunned or rooted now
    };

    struct Facts
    {
        Vec2 runner;
        float runnerSpeed = 7.f;
        std::vector<Chaser> chasers;
        std::vector<Vec2> toward;               // the toward set's live members (not the runner)
        std::optional<Vec2> current;            // the end of the runner's walk under way (its spline's end)
    };

    // Weights and limits (yards of gap are the unit).
    constexpr float kPassWeight = 1.f;
    constexpr float kTowardWeight = 0.5f;
    constexpr float kNearWeight = 0.5f;
    constexpr float kCornerWeight = 2.f;
    constexpr float kTurnWeight = 1.f;
    constexpr float kKeepSlack = 1.5f;
    constexpr float kHeldSpeedFactor = 0.3f;
    constexpr float kBlockerClearYd = 1.f;      // a leg end this close to a blocker's edge is inside it
    constexpr float kBlockerSideYd = 2.5f;      // candidates round a blocker stand this far off its edge
    constexpr float kBlockerReachYd = 25.f;     // blockers this near the runner get candidates
    constexpr std::size_t kBearings = 24;
    constexpr std::size_t kMaxProbes = 8;       // `ok` calls per pick (the navmesh and hazard checks)
    constexpr float kPi = 3.14159265f;

    inline bool InsideBlocker(std::vector<Blocker> const& blockers, Vec2 p, float pad)
    {
        for (Blocker const& b : blockers)
            if (Dist(p, { b.x, b.y }) < b.r + pad)
                return true;
        return false;
    }

    // Distance from c to the segment a-b.
    inline float SegmentDistance(Vec2 a, Vec2 b, Vec2 c)
    {
        float const dx = b.x - a.x;
        float const dy = b.y - a.y;
        float const len2 = dx * dx + dy * dy;
        float t = len2 > 0.f ? ((c.x - a.x) * dx + (c.y - a.y) * dy) / len2 : 0.f;
        t = std::clamp(t, 0.f, 1.f);
        return Dist(c, { a.x + t * dx, a.y + t * dy });
    }

    // The shortest way from a to b round one circle (center o, radius r) that the straight line crosses: the two
    // tangents and the shorter arc between their touch points. The straight distance when it does not cross, or when
    // either end is inside the circle.
    inline float AroundCircle(Vec2 a, Vec2 b, Vec2 o, float r)
    {
        float const straight = Dist(a, b);
        float const da = Dist(a, o);
        float const db = Dist(b, o);
        if (da <= r || db <= r || SegmentDistance(a, b, o) >= r)
            return straight;
        float const ta = std::sqrt(da * da - r * r);
        float const tb = std::sqrt(db * db - r * r);
        float const angAO = std::atan2(a.y - o.y, a.x - o.x);
        float const angBO = std::atan2(b.y - o.y, b.x - o.x);
        float between = std::fabs(angAO - angBO);
        if (between > kPi)
            between = 2.f * kPi - between;
        float const arc = between - std::acos(std::clamp(r / da, -1.f, 1.f)) - std::acos(std::clamp(r / db, -1.f, 1.f));
        return ta + tb + r * std::max(0.f, arc);
    }

    // A chaser's way to p: round the crossed blocker that lengthens it most (one blocker: the pillar the runner hides
    // behind).
    inline float Detour(Vec2 from, Vec2 to, std::vector<Blocker> const& blockers)
    {
        float best = Dist(from, to);
        for (Blocker const& b : blockers)
            best = std::max(best, AroundCircle(from, to, { b.x, b.y }, b.r));
        return best;
    }

    inline Vec2 Center(std::vector<Vec2> const& pts)
    {
        Vec2 c;
        for (Vec2 const& p : pts)
        {
            c.x += p.x;
            c.y += p.y;
        }
        if (!pts.empty())
        {
            c.x /= static_cast<float>(pts.size());
            c.y /= static_cast<float>(pts.size());
        }
        return c;
    }

    // `inside`: the point is on the floor the runner may use (the fight's bounds; cheap, called for the look-ahead).
    using Inside = std::function<bool(Vec2)>;
    // `ok`: the expensive check of a leg end (the navmesh, the hazards at arrival), at most kMaxProbes per pick.
    using Ok = std::function<bool(Vec2)>;

    struct Choice
    {
        Vec2 point;
        bool rest = false;      // stand: every chaser held and far (Spec::restYd)
        bool kept = false;      // the current walk's end, kept
        bool checked = false;   // it passed `ok` (false: nothing did; the best inside point anyway)
        float score = 0.f;
    };

    // The score of one leg end (nullopt: out: inside a blocker, out of bounds, or its leg crosses a blocker).
    inline std::optional<float> Score(Spec const& s, Facts const& f, Vec2 p, Inside const& inside)
    {
        if (InsideBlocker(s.blockers, p, kBlockerClearYd) || (inside && !inside(p)))
            return std::nullopt;
        for (Blocker const& b : s.blockers)
            if (SegmentDistance(f.runner, p, { b.x, b.y }) < b.r)
                return std::nullopt;
        float const leg = Dist(f.runner, p);
        float const tRun = leg / std::max(0.1f, f.runnerSpeed);
        float gap = 1e9f;
        float pass = 0.f;
        for (Chaser const& c : f.chasers)
        {
            float const speed = c.held ? c.speed * kHeldSpeedFactor : c.speed;
            gap = std::min(gap, Detour(c.pos, p, s.blockers) - speed * tRun);
            float const now = Dist(c.pos, f.runner);
            float const closest = SegmentDistance(f.runner, p, c.pos);
            if (closest < now)
                pass += now - closest;
        }
        if (f.chasers.empty())
            gap = 0.f;
        float score = gap - kPassWeight * pass;
        if (!f.toward.empty())
        {
            float const dT = Dist(p, Center(f.toward));
            score -= kTowardWeight * std::max(0.f, dT - s.farYd) + kNearWeight * std::max(0.f, s.nearYd - dT);
        }
        if (leg > 0.1f)
        {
            float const ux = (p.x - f.runner.x) / leg;
            float const uy = (p.y - f.runner.y) / leg;
            float const look = 0.6f * s.legYd;
            int blocked = 0;
            for (float a : { 0.f, kPi / 4.f, -kPi / 4.f })
            {
                float const cx = ux * std::cos(a) - uy * std::sin(a);
                float const cy = ux * std::sin(a) + uy * std::cos(a);
                Vec2 const q{ p.x + cx * look, p.y + cy * look };
                if (InsideBlocker(s.blockers, q, 0.f) || (inside && !inside(q)))
                    ++blocked;
            }
            score -= kCornerWeight * static_cast<float>(blocked);
            if (f.current)
            {
                float const hx = f.current->x - f.runner.x;
                float const hy = f.current->y - f.runner.y;
                float const hl = std::sqrt(hx * hx + hy * hy);
                if (hl > 0.5f)
                {
                    float const cosA = std::clamp((hx * ux + hy * uy) / hl, -1.f, 1.f);
                    score -= kTurnWeight * std::acos(cosA);
                }
            }
        }
        return score;
    }

    inline std::vector<Vec2> Candidates(Spec const& s, Facts const& f)
    {
        std::vector<Vec2> out;
        for (float frac : { 1.f, 0.5f })
            for (std::size_t i = 0; i < kBearings; ++i)
            {
                float const a = 2.f * kPi * static_cast<float>(i) / static_cast<float>(kBearings);
                out.push_back({ f.runner.x + std::cos(a) * s.legYd * frac, f.runner.y + std::sin(a) * s.legYd * frac });
            }
        Vec2 const from = f.chasers.empty() ? f.runner : f.chasers.front().pos;
        for (Blocker const& b : s.blockers)
        {
            if (Dist(f.runner, { b.x, b.y }) > kBlockerReachYd)
                continue;
            float const base = std::atan2(b.y - from.y, b.x - from.x);     // chaser -> blocker: its back is at 0
            float const rr = b.r + kBlockerSideYd;
            for (float a : { 0.f, kPi / 2.f, -kPi / 2.f, kPi / 4.f, -kPi / 4.f })
                out.push_back({ b.x + std::cos(base + a) * rr, b.y + std::sin(base + a) * rr });
        }
        return out;
    }

    // The runner's next leg end.
    inline Choice Pick(Spec const& s, Facts const& f, Inside const& inside, Ok const& ok)
    {
        Choice out;
        out.point = f.runner;
        if (s.restYd > 0.f && !f.chasers.empty() && std::all_of(f.chasers.begin(), f.chasers.end(),
            [&](Chaser const& c) { return c.held && Dist(c.pos, f.runner) > s.restYd; }))
        {
            out.rest = true;
            out.checked = true;
            return out;
        }

        struct Scored
        {
            Vec2 p;
            float score;
        };
        std::vector<Scored> scored;
        for (Vec2 const& p : Candidates(s, f))
            if (std::optional<float> const sc = Score(s, f, p, inside))
                scored.push_back({ p, *sc });
        std::stable_sort(scored.begin(), scored.end(), [](Scored const& a, Scored const& b)
        {
            return a.score > b.score;
        });

        // Keep the walk under way while it is still a good leg.
        if (f.current && Dist(*f.current, f.runner) > s.advanceYd)
            if (std::optional<float> const kept = Score(s, f, *f.current, inside))
                if (scored.empty() || *kept >= scored.front().score - kKeepSlack)
                {
                    out.point = *f.current;
                    out.kept = true;
                    out.checked = true;
                    out.score = *kept;
                    return out;
                }

        std::size_t probes = 0;
        for (Scored const& c : scored)
        {
            if (probes >= kMaxProbes)
                break;
            ++probes;
            if (!ok || ok(c.p))
            {
                out.point = c.p;
                out.checked = true;
                out.score = c.score;
                return out;
            }
        }
        if (!scored.empty())
        {
            out.point = scored.front().p;
            out.score = scored.front().score;
        }
        return out;
    }
}

#endif
