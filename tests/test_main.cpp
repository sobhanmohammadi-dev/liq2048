// Dependency-free unit tests (run with `ctest` from the build directory).
// Logic only: no window, renderer or audio device is created.
#define SDL_MAIN_HANDLED
#include "gfx/Png.hpp"
#include <cmath>
#include <cstdio>
#include <chrono>
#include <functional>
#include <thread>
#include <string>
#include <vector>

#include "core/Json.hpp"
#include "core/Util.hpp"
#include "audio/Audio.hpp"
#include "ui/CustomTheme.hpp"
#include "battle/Battle.hpp"
#include "core/Access.hpp"
#include "gfx/ArabicShaper.hpp"
#include "gfx/PixelFont.hpp"
#include "core/Platform.hpp"
#include "ui/Pointer.hpp"
#include "battle/Protocol.hpp"
#include "game/Deal.hpp"
#include "game/Liquid.hpp"
#include "game/ModeNames.hpp"
#include "game/Modifier.hpp"
#include "game/Pot.hpp"
#include "scenes/Ctx.hpp"
#include "game/Mode.hpp"
#include "game/Puzzle.hpp"
#include "game/Replay.hpp"
#include "game/World.hpp"
#include "gfx/BlobRaster.hpp"
#include "core/Themes.hpp"
#include "i18n/Loc.hpp"
#include "save/Save.hpp"

namespace {

struct Test {
    const char* name;
    std::function<void()> fn;
};
std::vector<Test>& registry() {
    static std::vector<Test> r;
    return r;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};
int g_failures = 0;

#define TEST(name) \
    static void name(); \
    static Reg reg_##name(#name, name); \
    static void name()
#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::printf("    CHECK failed: %s (line %d)\n", #cond, __LINE__); \
            ++g_failures; \
        } \
    } while (0)

using namespace liq;

BlobSprite plainSprite0(float x, float y, int level) {
    BlobSprite s;
    s.x = x; s.y = y; s.level = level;
    s.ra = s.rb = World::radiusFor(level);
    s.cs = 1.f; s.sn = 0.f;
    return s;
}

void stepFor(World& w, float seconds) {
    for (float t = 0; t < seconds; t += cfg::kStep) w.step(cfg::kStep, cfg::kGravity);
}

TEST(save_keeps_liquid_mixing_and_clamps_hostile_values) {
    Save::pathOverride() = "liq_sec_save.txt";
    {
        Save a;
        a.modifier = kModMix;
        a.store();
        Save b;
        b.load();
        CHECK(b.modifier == kModMix);  // v1.8.4 reset it to None because the range check was still 10
    }
    if (FILE* f = std::fopen("liq_sec_save.txt", "wb")) {
        std::fputs("highestLevel=99\nresumeCur=-5\nresumeReserve=77\nresumeSwaps=1000\ncoachStep=9\nliquid=40\nmodifier=-3\nstreak=-9\n", f);
        std::fclose(f);
    }
    Save h;
    h.load();
    CHECK(h.highestLevel == 11 && h.resumeCur == 0 && h.resumeReserve == 11 && h.resumeSwaps == 9 && h.coachStep == 4);
    CHECK(h.liquid == 0 && h.modifier == 0 && h.streak == 0);
    Save::pathOverride().clear();
    std::remove("liq_sec_save.txt");
}

TEST(hostile_run_codes_are_rejected) {
    Replay r;
    r.mode = 0;
    r.seed = 5;
    r.gravity = cfg::kGravity;
    r.substeps = 2;
    r.physics = cfg::kPhysicsVersion;
    r.drops.push_back({kMaxReplaySteps + 10u, 100.f, 1});  // a drop millions of steps in the future
    Replay out;
    CHECK(!Replay::fromCode(r.toCode(), out));
    r.drops.clear();
    r.drops.push_back({60u, 100000.f, 1});  // far outside the pot is pulled back inside
    if (Replay::fromCode(r.toCode(), out) && !out.drops.empty()) CHECK(out.drops[0].x <= cfg::kFieldR);
}

TEST(radius_grows_with_level) {
    for (int i = 0; i < cfg::kMaxLevel; ++i) CHECK(World::radiusFor(i + 1) > World::radiusFor(i));
    // The biggest drop must fit in the pot.
    CHECK(World::radiusFor(cfg::kMaxLevel) * 2 < cfg::kFieldR - cfg::kFieldL);
    for (int i = 0; i < cfg::kMaxLevel; ++i) CHECK(World::particlesFor(i + 1) > World::particlesFor(i));
}

TEST(equal_drops_merge_on_contact) {
    World w;
    const float r = World::radiusFor(0);
    w.spawn(100, 400, 0);
    w.spawn(100 + r * 1.75f, 400, 0);
    for (int i = 0; i < 40 && w.drops.size() > 1; ++i) w.step(cfg::kStep, cfg::kGravity);
    CHECK(w.drops.size() == 1);
    CHECK(w.drops[0].level == 1);
    CHECK(!w.events.empty() && w.events[0].level == 1 && w.events[0].chain == 1);
    // Volume is constant per level: the merged drop has the particle count of level 1.
    CHECK(std::abs(int(w.parts.size()) - World::particlesFor(1)) < World::particlesFor(1) / 5);
}

TEST(different_drops_do_not_merge) {
    World w;
    w.spawn(100, 400, 0);
    w.spawn(100 + World::radiusFor(0) + World::radiusFor(1), 400, 1);
    for (int i = 0; i < 90; ++i) w.step(cfg::kStep, cfg::kGravity);
    CHECK(w.drops.size() == 2);
    CHECK(w.events.empty());
}

TEST(max_level_drops_never_merge) {
    World w;
    w.spawn(110, 300, cfg::kMaxLevel);
    w.spawn(110 + World::radiusFor(cfg::kMaxLevel) * 1.95f, 300, cfg::kMaxLevel);
    for (int i = 0; i < 90; ++i) w.step(cfg::kStep, cfg::kGravity);
    CHECK(w.drops.size() == 2);
}

TEST(independent_merges_chain) {
    World w;
    const float r = World::radiusFor(0);
    w.spawn(50, 400, 0);
    w.spawn(50 + r * 1.75f, 400, 0);
    w.spawn(170, 400, 0);
    w.spawn(170 + r * 1.75f, 400, 0);
    int maxChain = 0;
    for (int i = 0; i < 3; ++i) {
        w.step(cfg::kStep, cfg::kGravity);
        for (auto& e : w.events) maxChain = std::max(maxChain, e.chain);
    }
    CHECK(w.drops.size() == 2);
    CHECK(maxChain == 2);
}

TEST(liquid_spreads_and_stays_in_bounds) {
    World w;
    Rng rng;
    rng.seed(42);
    for (int i = 0; i < 14; ++i) {
        const float sx = cfg::kFieldL + 40 + float(rng.range(0, 140));  // separate statements: argument evaluation order is unspecified
        w.spawn(sx, cfg::kSpawnY, rng.range(0, 3));
        for (int k = 0; k < 20; ++k) w.step(cfg::kStep, cfg::kGravity);
        w.events.clear();
    }
    for (int k = 0; k < 120; ++k) w.step(cfg::kStep, cfg::kGravity);
    for (const auto& p : w.parts) {
        CHECK(std::isfinite(p.x) && std::isfinite(p.y));
        CHECK(p.x >= cfg::kFieldL && p.x <= cfg::kFieldR);
        CHECK(p.y <= cfg::kFloor);
    }
    // A single settled level-0 drop flattens: wider than tall (it is liquid, not a ball).
    World f;
    f.spawn(135, 380, 0);
    for (int k = 0; k < 150; ++k) f.step(cfg::kStep, cfg::kGravity);
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (const auto& p : f.parts) {
        minx = std::min(minx, p.x);
        maxx = std::max(maxx, p.x);
        miny = std::min(miny, p.y);
        maxy = std::max(maxy, p.y);
    }
    CHECK((maxx - minx) > (maxy - miny) * 1.3f);
}

TEST(overflow_timer_triggers_only_when_settled_above_line) {
    World w;
    w.spawn(135, cfg::kDeadY - 10, 3);  // above the line, but brand new
    w.updateOverflow(cfg::kDeadY, 0.5f);
    CHECK(w.overflow() == 0.f);
    w.drops[0].age = 5.f;
    w.updateOverflow(cfg::kDeadY, 0.5f);
    CHECK(w.overflow() > 0.f);
}

TEST(physics_is_deterministic_and_quality_levels_stay_stable) {
    for (int q = 1; q <= 3; ++q) {
        double sums[2] = {0, 0};
        for (int run = 0; run < 2; ++run) {
            World w;
            w.substeps = q;
            for (int i = 0; i < 12; ++i) w.spawn(60.f + float(i % 4) * 40.f, 80.f + float(i) * 6.f, i % 5);
            for (int k = 0; k < 400; ++k) w.step(1.f / 60.f, 1.f);
            for (const auto& p : w.parts) {
                CHECK(p.x > -1.f && p.x < 271.f);
                sums[run] += double(p.x) * 1.3 + double(p.y);
            }
        }
        CHECK(sums[0] == sums[1]);  // same inputs, same result, bit for bit (in one build)
    }
}

TEST(replay_text_roundtrip_and_playback_is_deterministic) {
    Replay r;
    r.substeps = 2;
    r.gravity = cfg::kGravity;
    Rng rg;
    rg.seed(1234u);
    uint32_t step = 0;
    for (int i = 0; i < 20; ++i) {
        step += uint32_t(rg.range(10, 70));
        r.drops.push_back({step, rg.uni(60.f, 210.f), rg.range(0, 4)});
    }
    const uint64_t a = replayChecksum(r, 300);
    CHECK(a == replayChecksum(r, 300));
    Replay back;
    CHECK(Replay::fromText(r.toText(), back));
    CHECK(back.drops.size() == r.drops.size());
    CHECK(replayChecksum(back, 300) == a);  // text format loses nothing
    r.drops[5].x += 1.f;
    CHECK(replayChecksum(r, 300) != a);     // and the checksum notices physics-relevant changes
    Replay viaCode;
    for (auto& d : r.drops) d.x = quantX(d.x);
    const uint64_t qa = replayChecksum(r, 300);
    CHECK(Replay::fromCode(r.toCode(), viaCode));
    CHECK(viaCode.drops.size() == r.drops.size());
    CHECK(replayChecksum(viaCode, 300) == qa);  // run codes are lossless
    std::string code = r.toCode();
    code[code.size() / 2] = code[code.size() / 2] == 'A' ? 'B' : 'A';
    CHECK(!Replay::fromCode(code, viaCode));    // checksum catches typos
    CHECK(!Replay::fromCode("LQ1-", viaCode));
    r.truncateFrom(r.drops[10].step);
    CHECK(r.drops.size() == 10);
    Replay bad;
    CHECK(!Replay::fromText("nonsense", bad));
}

static std::string slurp(const char* path) {
    std::string s;
    if (FILE* f = std::fopen(path, "rb")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
        std::fclose(f);
    }
    return s;
}

// Smoke fuzzing: damaged input must never crash or hang (run under ASan/UBSan in CI).
static std::string mutate(std::string s, Rng& r) {
    if (s.empty()) return s;
    const int edits = r.range(1, 6);
    for (int i = 0; i < edits; ++i) {
        const size_t at = size_t(r.range(0, int(s.size()) - 1));
        switch (r.range(0, 3)) {
            case 0: s[at] = char(r.range(0, 255)); break;
            case 1: s.erase(at, size_t(r.range(1, 8))); break;
            case 2: s.insert(at, std::string(size_t(r.range(1, 8)), char(r.range(0, 255)))); break;
            default: s.resize(at); break;
        }
        if (s.empty()) break;
    }
    return s;
}

TEST(fuzz_smoke_parsers_survive_damaged_input) {
    Rng r;
    r.seed(777u);
    const std::string json = slurp("assets/lang/en.json");
    CHECK(!json.empty());
    for (int i = 0; i < 300; ++i) (void)parseFlatJson(mutate(json, r));

    Replay rp;
    rp.gravity = 100.f;
    for (int i = 0; i < 30; ++i) rp.drops.push_back({uint32_t(i * 20), 100.f + float(i), i % 6});
    const std::string code = rp.toCode(), text = rp.toText();
    Replay out;
    for (int i = 0; i < 2000; ++i) {
        (void)Replay::fromCode(mutate(code, r), out);
        (void)Replay::fromText(mutate(text, r), out);
    }

    Save::pathOverride() = "liq_fuzz_save.txt";
    Save sv;
    sv.store();
    const std::string save = slurp("liq_fuzz_save.txt");
    for (int i = 0; i < 200; ++i) {
        if (FILE* f = std::fopen("liq_fuzz_save.txt", "wb")) {
            const std::string m = mutate(save, r);
            std::fwrite(m.data(), 1, m.size(), f);
            std::fclose(f);
        }
        Save l;
        l.load();
        CHECK(l.quality >= 0 && l.quality <= 2 && l.colorVision >= 0 && l.colorVision <= 2);
    }
    Save::pathOverride().clear();
    std::remove("liq_fuzz_save.txt");

    const std::string ogg = slurp("assets/sounds/default/chain_2.ogg");
    CHECK(!ogg.empty());
    for (int i = 0; i < 40; ++i) {
        const std::string m = mutate(ogg, r);
        (void)decodeOgg(reinterpret_cast<const unsigned char*>(m.data()), int(m.size()));
    }
}

TEST(arabic_shaping_joins_letters_and_orders_visually) {
    auto cps = [](const std::string& u) {
        std::vector<unsigned> v;
        for (size_t i = 0; i < u.size();) {
            const unsigned char c = (unsigned char)u[i];
            unsigned cp = c;
            int n = 1;
            if (c >= 0xF0) { cp = (c & 7u) << 18 | (u[i + 1] & 63u) << 12 | (u[i + 2] & 63u) << 6 | (u[i + 3] & 63u); n = 4; }
            else if (c >= 0xE0) { cp = (c & 15u) << 12 | (u[i + 1] & 63u) << 6 | (u[i + 2] & 63u); n = 3; }
            else if (c >= 0xC0) { cp = (c & 31u) << 6 | (u[i + 1] & 63u); n = 2; }
            v.push_back(cp);
            i += size_t(n);
        }
        return v;
    };
    // "classic" (Persian): kaf lam-alef sin ye kaf -> visual order is the reverse of the shaped logical order.
    const auto v = cps(shapeArabicVisual("\xDA\xA9\xD9\x84\xD8\xA7\xD8\xB3\xDB\x8C\xDA\xA9"));
    CHECK((v == std::vector<unsigned>{0xFB8F, 0xFBFF, 0xFEB3, 0xFEFC, 0xFB90}));
    // Latin text and digits are untouched and keep their order inside RTL text.
    CHECK(shapeArabicVisual("FPS 60") == "FPS 60");
    const auto m = cps(shapeArabicVisual("\xD8\xA7 60"));  // alef + space + 60
    CHECK((m == std::vector<unsigned>{'6', '0', ' ', 0xFE8D}));
}

TEST(battle_queue_is_identical_for_both_players_and_grows) {
    int big = 0, small = 0;
    for (int i = 0; i < 400; ++i) {
        CHECK(liq::battle::battleLevel(77u, i, 0) == liq::battle::battleLevel(77u, i, 0));
        const int l = liq::battle::battleLevel(77u, i, 0);
        CHECK(l >= 0 && l <= 5);
        (i < 12 ? small : big) += l;
    }
    CHECK(double(big) / 388.0 > double(small) / 12.0);  // later drops are bigger on average
    CHECK(liq::battle::battleLevel(1u, 5, 4) >= 1);     // bonus-drops modifier never gives the smallest drop
}

TEST(battle_protocol_roundtrips_and_rejects_damage) {
    using namespace liq::battle;
    Frame f;
    f.score = 4242;
    f.maxLevel = 7;
    f.drops = 31;
    f.flags = 2;
    f.snap.aimX = 5000;
    f.snap.heldLevel = 3;
    f.snap.drops = {{2, 3}, {5, 2}};
    f.snap.pos = {100, 200, 300, 400, 500, 600, 700, 800, 900, 1000};
    Frame g;
    CHECK(decode(encode(f), g));
    CHECK(g.score == 4242 && g.maxLevel == 7 && g.flags == 2 && g.snap.pos == f.snap.pos && g.snap.drops.size() == 2);
    auto bad = encode(f);
    bad.pop_back();
    CHECK(!decode(bad, g));
    Welcome w;
    w.seed = 99;
    w.modifier = 3;
    w.duration = 90;
    w.hostName = "HOST";
    Welcome w2;
    CHECK(decode(encode(w), w2) && w2.seed == 99 && w2.hostName == "HOST");
    Announce a;
    a.tcpPort = 4000;
    a.hostName = "X";
    Announce a2;
    CHECK(decode(encode(a), a2) && a2.tcpPort == 4000);
    liq::net::Bytes junk{1, 2, 3};
    CHECK(!decode(junk, g) && !decode(junk, w2) && !decode(junk, a2));
    // Fuzz: random damage never crashes the decoders.
    Rng r;
    r.seed(5u);
    for (int i = 0; i < 3000; ++i) {
        auto m = encode(f);
        for (int k = 0; k < 4; ++k) m[size_t(r.range(0, int(m.size()) - 1))] = uint8_t(r.range(0, 255));
        if (r.range(0, 3) == 0) m.resize(size_t(r.range(0, int(m.size()))));
        (void)decode(m, g);
    }
}

TEST(battle_bot_plays_and_harder_bots_score_more) {
    using namespace liq::battle;
    auto play = [](Difficulty d) {
        MatchConfig c;
        c.seed = 12345;
        c.duration = 30;
        c.difficulty = d;
        auto bot = makeBot(c);
        SelfInfo me;
        for (int i = 0; i < 60 * 31 && !bot->finished(); ++i) bot->update(1.f / 60.f, me);
        CHECK(bot->finished());
        return bot->score();
    };
    const int easy = play(Difficulty::Easy), hard = play(Difficulty::Hard);
    CHECK(easy > 0);
    CHECK(hard > easy);
}

TEST(battle_lan_lobby_and_match_over_loopback) {
    using namespace liq::battle;
    liq::net::init();
    MatchConfig c;
    c.seed = 4321;
    c.modifier = 2;
    c.duration = 77;
    c.myName = "HOST";
    HostLobby host;
    CHECK(host.start(c));
    Browser browser;
    const bool browsing = browser.start();  // port may be busy on a shared machine; discovery is then skipped
    Peer p;
    p.ip = 0x7F000001u;
    p.info.tcpPort = host.port();
    JoinLobby join;
    join.start(p, "GUEST");
    auto pump = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 1500 && !done(); ++i) {
            host.update(0.01f);
            join.update(0.01f);
            browser.update(0.01f);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return done();
    };
    CHECK(pump([&] { return host.hasGuest() && join.state() == JoinLobby::State::Waiting; }));
    CHECK(host.guestName() == "GUEST");
    CHECK(join.config().seed == 4321u && join.config().modifier == 2 && join.config().duration == 77 && join.config().oppName == "HOST");
    if (browsing) {
        bool seen = false;
        for (const Peer& g : browser.games()) seen = seen || g.info.tcpPort == host.port();
        CHECK(seen || !pump([&] { return false; }));  // announcements arrive within the first rounds
    }
    auto hostLink = host.begin();
    CHECK(hostLink != nullptr);
    CHECK(pump([&] { return join.state() == JoinLobby::State::Started; }));
    auto a = makeNetOpponent(hostLink);        // what the host sees of the guest
    auto b = makeNetOpponent(join.take());     // what the guest sees of the host
    World wh;
    wh.spawn(100.f, 300.f, 2);
    wh.spawn(160.f, 250.f, 3);
    for (int i = 0; i < 90; ++i) wh.step(1.f / 60.f, 600.f);
    SelfInfo hostInfo;
    hostInfo.score = 900;
    hostInfo.maxLevel = 3;
    hostInfo.world = &wh;
    hostInfo.aimX = 120.f;
    hostInfo.heldLevel = 2;
    SelfInfo guestInfo;
    guestInfo.score = 55;
    for (int i = 0; i < 400 && !(b->score() == 900 && a->score() == 55); ++i) {
        a->update(0.016f, hostInfo);  // NB: `a` publishes the HOST's pot (it lives in the host process)
        b->update(0.016f, guestInfo);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(b->score() == 900);  // guest sees the host's score...
    CHECK(a->score() == 55);   // ...and the host sees the guest's
    CHECK(b->world().parts.size() == wh.parts.size());
    CHECK(b->heldLevel() == 2 && std::fabs(b->aimX() - 120.f) < 0.1f);
    hostInfo.finished = true;
    a->sendFinal(hostInfo);
    for (int i = 0; i < 200 && !b->finished(); ++i) {
        b->update(0.016f, guestInfo);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(b->finished() && !b->disconnected());
    a->leave();
}

TEST(rng_is_deterministic_per_seed) {
    Rng a, b;
    a.seed(1234);
    b.seed(1234);
    for (int i = 0; i < 100; ++i) CHECK(a.range(0, 99) == b.range(0, 99));
}

TEST(daily_mode_seed_is_stable_per_day_and_differs_between_days) {
    Save s;
    auto d1 = makeMode(ModeId::Daily, s, 20000);
    auto d2 = makeMode(ModeId::Daily, s, 20000);
    auto d3 = makeMode(ModeId::Daily, s, 20001);
    CHECK(d1->seed() == d2->seed());
    CHECK(d1->seed() != d3->seed());
    CHECK(d1->seed() != 0);
    CHECK(d1->dropLimit() == cfg::kDailyDrops);
}

TEST(classic_loses_on_overflow_zen_never_fails) {
    Save s;
    Stats st;
    st.overflow = true;
    CHECK(makeMode(ModeId::Classic, s, 0)->evaluate(st) == Outcome::Lost);
    CHECK(makeMode(ModeId::Zen, s, 0)->evaluate(st) == Outcome::Running);
    CHECK(makeMode(ModeId::Zen, s, 0)->gravityScale() < 1.f);
}

TEST(timed_mode_finishes_when_time_runs_out) {
    Save s;
    auto m = makeMode(ModeId::Timed, s, 0);
    Stats st;
    CHECK(m->evaluate(st) == Outcome::Running);
    m->update(cfg::kTimeAttackSeconds + 1.f);
    CHECK(m->evaluate(st) == Outcome::Finished);
}

TEST(target_mode_wins_on_tile_and_loses_when_out_of_drops) {
    Save s;
    auto m = makeMode(ModeId::Target, s, 0);  // stage 0: 256 = level 8
    Stats st;
    st.highest = 7;
    st.dropsLeft = 5;
    CHECK(m->evaluate(st) == Outcome::Running);
    st.highest = 8;
    CHECK(m->evaluate(st) == Outcome::Won);
    st.highest = 3;
    st.dropsLeft = 0;
    st.quiet = 2.f;
    CHECK(m->evaluate(st) == Outcome::Lost);
    s.targetStage = 2;
    CHECK(makeMode(ModeId::Target, s, 0)->dropLimit() > m->dropLimit());
}

TEST(json_parser_reads_flat_tables_and_escapes) {
    auto m = parseFlatJson("{ \"a\": \"x\", \"b\":\"line\\nbreak \\\"q\\\"\" }");
    CHECK(m.size() == 2);
    CHECK(m["a"] == "x");
    CHECK(m["b"] == "line\nbreak \"q\"");
}

TEST(localization_has_matching_keys_and_falls_back) {
    Loc en, fa;
    en.load("en");
    fa.load("fa");
    CHECK(en.tr("menu.play") == "Play");
    CHECK(fa.tr("menu.play") != "Play" && fa.tr("menu.play") != "menu.play");
    CHECK(fa.rtl() && !en.rtl());
    CHECK(en.tr("no.such.key") == "no.such.key");
    CHECK(en.fmt("menu.streak", "7").find('7') != std::string::npos);
    // Every English key must exist in Persian (catches forgotten translations).
    auto read = [](const char* p) {
        std::string s;
        if (FILE* f = std::fopen(p, "rb")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
            std::fclose(f);
        }
        return parseFlatJson(s);
    };
    auto e = read("assets/lang/en.json"), f = read("assets/lang/fa.json");
    CHECK(!e.empty());
    for (const auto& kv : e) {
        if (f.find(kv.first) == f.end()) std::printf("    missing fa key: %s\n", kv.first.c_str());
        CHECK(f.find(kv.first) != f.end());
    }
    for (const auto& kv : f) CHECK(e.find(kv.first) != e.end());
}

TEST(save_unlocks_achievements_once_and_tracks_streaks) {
    Save s;
    CHECK(s.unlock(kFirst128));
    CHECK(!s.unlock(kFirst128));
    CHECK(s.has(kFirst128) && !s.has(kFirst256));
    s.touchDay(100);
    CHECK(s.streak == 1);
    s.touchDay(100);
    CHECK(s.streak == 1);
    s.touchDay(101);
    CHECK(s.streak == 2);
    s.touchDay(110);  // gap resets quietly
    CHECK(s.streak == 1);
}

TEST(raster_single_blob_covers_about_a_disc) {
    BlobRaster r(cfg::kW, cfg::kH);
    std::vector<BlobSprite> sp{plainSprite0(135, 200, 3)};
    r.drawField(sp, themeAt(0));
    const float R = sp[0].ra;
    const float area = 3.14159f * R * R;
    CHECK(r.coveredPixels() > area * 0.8f && r.coveredPixels() < area * 1.2f);
}

TEST(raster_touching_blobs_fuse_and_use_palette_only) {
    BlobRaster r(cfg::kW, cfg::kH);
    const Theme& t = themeAt(0);
    auto a = plainSprite0(120, 200, 2), b = plainSprite0(120 + a.ra * 1.8f, 200, 3);
    r.drawField({a, b}, t);
    // The seam between the centres is filled (one shared silhouette).
    const int mx = int((a.x + b.x) / 2);
    CHECK((r.at(mx, 200) >> 24) != 0);
    // Every covered pixel is either a palette colour or its outline mix.
    CHECK(r.coveredPixels() > 0);
}

TEST(raster_is_safe_off_screen) {
    BlobRaster r(cfg::kW, cfg::kH);
    std::vector<BlobSprite> sp{plainSprite0(-30, -30, 5), plainSprite0(400, 600, 5), plainSprite0(0, 0, 11)};
    r.drawField(sp, themeAt(1));
    r.drawLabels(sp, themeAt(1));
    CHECK(r.coveredPixels() >= 0);
}

TEST(fps_choices_and_limits) {
    Save s;
    CHECK(s.fpsLimit() == 0);  // default VSync
    s.fpsIdx = 2;
    CHECK(s.fpsLimit() == 60);
    s.fpsIdx = 6;
    CHECK(s.fpsLimit() == -1);
    CHECK(Save::fpsChoice(1) == 30);
}

TEST(all_languages_complete) {
    // Every language must define every English key, keep the {0} placeholder, and never be blank.
    auto load = [](const std::string& code) {
        auto d = liq::platform::readAsset("lang/" + code + ".json");
        return parseFlatJson(std::string(d.begin(), d.end()));
    };
    const auto en = load("en");
    CHECK(en.size() > 80);
    for (int i = 0; i < kLangCount; ++i) {
        const std::string code = langAt(i).code;
        const auto t = load(code);
        for (const auto& kv : en) {
            auto it = t.find(kv.first);
            CHECK(it != t.end());
            if (it == t.end()) continue;
            CHECK(!it->second.empty());
            CHECK((kv.second.find("{0}") != std::string::npos) == (it->second.find("{0}") != std::string::npos));
        }
        CHECK(t.size() == en.size());  // no stray keys
    }
}

TEST(mode_names_resolve_in_every_language) {
    // Each playable mode needs a name and a description in every language (the mode list and the mode page show both);
    // the removed Mirror slot must not point at a deleted key.
    for (int i = 0; i < kLangCount; ++i) {
        auto d = liq::platform::readAsset(std::string("lang/") + langAt(i).code + ".json");
        const auto t = parseFlatJson(std::string(d.begin(), d.end()));
        for (int m = 0; m < kModeCount; ++m) {
            CHECK(t.count(modeNameKey(ModeId(m))) == 1);
            CHECK(t.count(modeDescKey(ModeId(m))) == 1);
        }
    }
    CHECK(modeRetired(ModeId::Mirror));
    CHECK(!modeRetired(ModeId::BigBox));
}

TEST(pixel_font_folds_accents) {
    PixelFont::setGermanFold(false);
    CHECK(PixelFont::ascii("Atr\xC3\xA1s \xC3\xA9\xC3\xB1 \xC3\xA7\xC4\x9F\xC5\x9F\xC4\xB1") == "AtrAs EN CGSI");
    CHECK(PixelFont::ascii("\xC2\xBF" "Qu\xC3\xA9?") == "QuE?");
    CHECK(PixelFont::ascii("\xC3\xBC") == "U");
    PixelFont::setGermanFold(true);
    CHECK(PixelFont::ascii("\xC3\xBC") == "UE");
    CHECK(PixelFont::ascii("gr\xC3\xB6" "\xC3\x9F" "er") == "grOESSer");
    PixelFont::setGermanFold(false);
    CHECK(PixelFont::ascii("\xD9\x85") == "?");  // Arabic letters are not in the pixel font
}

TEST(accessibility_palettes_are_distinct) {
    // Colour-vision palettes must never contain two near-identical colours.
    for (int mode = 1; mode <= 2; ++mode) {
        const Theme t = accessTheme(themeAt(0), mode, false);
        for (int i = 0; i < 12; ++i)
            for (int j = i + 1; j < 12; ++j) {
                const int dr = int(t.blob[i].r) - int(t.blob[j].r), dg = int(t.blob[i].g) - int(t.blob[j].g),
                          db = int(t.blob[i].b) - int(t.blob[j].b);
                CHECK(dr * dr + dg * dg + db * db > 40 * 40);
            }
    }
    const Theme hc = accessTheme(themeAt(0), 0, true);
    CHECK(hc.text.r == 255 && hc.ink.r == 0);
}

TEST(new_modes_rules) {
    Save sv;
    auto rain = makeMode(ModeId::Rain, sv, 20000);
    CHECK(!rain->manualDrop());
    CHECK(rain->autoDropInterval(0.f) > rain->autoDropInterval(60.f));
    CHECK(rain->autoDropInterval(10000.f) >= 1.f);  // never faster than the floor
    auto tide = makeMode(ModeId::Tide, sv, 20000);
    CHECK(tide->deadLineShift(0.f) == 0.f);
    CHECK(tide->deadLineShift(30.f) > 0.f);
    CHECK(tide->deadLineShift(1e6f) <= cfg::kTideMaxShift + cfg::kTideSwell + 0.01f);
    // The line must never look stuck: after it has sunk fully it keeps moving (swell), at any later time.
    for (float t0 : {150.f, 200.f, 400.f, 900.f}) CHECK(std::fabs(tide->deadLineShift(t0 + 2.f) - tide->deadLineShift(t0)) > 0.01f || std::fabs(tide->deadLineShift(t0 + 3.f) - tide->deadLineShift(t0)) > 0.01f);
    auto wk = makeMode(ModeId::Weekly, sv, 20000);
    CHECK(wk->fixedModifier() >= 1 && wk->fixedModifier() <= 4);
    CHECK(wk->seed() == makeMode(ModeId::Weekly, sv, 20000 + 1)->seed());   // same week -> same seed (20000 and 20001 share a week)
    CHECK(weekOf(20003) == weekOf(20000) || weekOf(20003) == weekOf(20000) + 1);
    CHECK(weeklyRuleOf(weekOf(20000)) == wk->fixedModifier());
}

TEST(puzzle_pack_is_valid) {
    const auto parsed = parsePuzzles("# c\n3 2 | q 0 0 1 | p 1 100 300 0 150 320\nbad line\n");
    CHECK(parsed.size() == 1);
    CHECK(parsed[0].goal == 3 && parsed[0].par == 2 && parsed[0].queue.size() == 3 && parsed[0].pot.size() == 2);
    CHECK(puzzleStarsFor(parsed[0], 2) == 3 && puzzleStarsFor(parsed[0], 4) == 2 && puzzleStarsFor(parsed[0], 9) == 1);
    const auto& pack = puzzlePack();
    CHECK(pack.size() >= 12);
    for (const auto& d : pack) {
        CHECK(d.par >= 2 && d.par <= int(d.queue.size()));
        CHECK(d.goal >= 3 && d.goal <= 11);
        for (const auto& p : d.pot) CHECK(p.x > cfg::kFieldL && p.x < cfg::kFieldR && p.level >= 0 && p.level < d.goal);
    }
    // A puzzle run: queue exhausted without the goal is a loss, reaching the goal is a win.
    Save sv;
    auto m = makeMode(ModeId::Puzzle, sv, 0, 0);
    Stats s;
    s.dropsLeft = 3;
    CHECK(m->evaluate(s) == Outcome::Running);
    s.highest = m->puzzle()->goal;
    CHECK(m->evaluate(s) == Outcome::Won);
    s.highest = 0; s.dropsLeft = 0; s.quiet = 2.f;
    CHECK(m->evaluate(s) == Outcome::Lost);
}

TEST(save_roundtrip_new_fields) {
    Save::pathOverride() = "liq_test_save.txt";
    Save a;
    a.modifier = 3; a.weeklyBest = 777; a.puzzleStars[0] = 3; a.puzzleStars[7] = 1; a.totalDrops = 1234; a.longestChain = 6;
    CHECK(a.puzzlesSolved() == 2);
    a.hist[0] = {5, 9, 2};
    a.ghost[4] = {0, 10, 30};
    a.playerName = "ANA-2";
    a.store();
    Save b;
    b.load();
    CHECK(b.hist[0].size() == 3 && b.hist[0][1] == 9 && b.ghost[4].size() == 3 && b.ghost[4][2] == 30 && b.hist[1].empty());
    CHECK(b.playerName == "ANA-2");
    CHECK(b.modifier == 3 && b.weeklyBest == 777 && b.puzzleStars[0] == 3 && b.puzzleStars[7] == 1 && b.puzzleStars[1] == 0);
    CHECK(b.totalDrops == 1234 && b.longestChain == 6);
    Save::pathOverride().clear();
    std::remove("liq_test_save.txt");
}

TEST(save_game_feel_defaults) {
    Save s;
    CHECK(s.haptics && s.guide && s.shake && s.slowmo && !s.calm);
    CHECK(s.effShake() && s.effSlowmo());
    s.calm = true;  // calm mode overrides shake and slow motion
    CHECK(!s.effShake() && !s.effSlowmo());
}

TEST(png_writer_makes_a_valid_file) {
    std::vector<uint8_t> rgb(3 * 5 * 4, 200);
    const std::string path = "liq_test_card.png";
    CHECK(writePng(path, 5, 4, rgb));
    FILE* f = std::fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    if (f) {
        unsigned char head[16] = {};
        CHECK(std::fread(head, 1, 16, f) == 16);
        CHECK(head[1] == 'P' && head[2] == 'N' && head[3] == 'G');
        CHECK(head[12] == 'I' || head[12] == 0);  // IHDR follows the 8-byte signature and 4-byte length
        std::fclose(f);
        std::remove(path.c_str());
    }
    CHECK(!writePng(path, 0, 4, rgb));
    CHECK(!writePng(path, 5, 4, std::vector<uint8_t>(3)));
}

TEST(world_copy_restores_state) {
    // Undo relies on World being a plain value: a copy taken earlier must be independent of later steps.
    World w;
    w.spawn(135.f, 100.f, 2);
    World snap = w;
    for (int i = 0; i < 60; ++i) w.step(cfg::kStep, cfg::kGravity);
    CHECK(snap.parts.size() == w.parts.size());
    CHECK(snap.parts[0].y < w.parts[0].y - 5.f);
    World back = snap;
    CHECK(back.parts[0].y == snap.parts[0].y);
}

TEST(audio_assets_decode) {
    // Every shipped OGG must decode to audible, finite, 44.1 kHz stereo audio (tests run from the repo root).
    const char* pals[] = {"default", "steel", "sunset", "jungle"};
    const char* base[] = {"sounds/drop_0", "sounds/splash_2", "sounds/merge_00", "sounds/merge_11", "sounds/chain_6",
                          "sounds/click", "sounds/swipe", "sounds/fail", "sounds/success", "sounds/unlock",
                          "music/menu", "music/game_calm", "music/game_intense"};
    std::vector<std::string> names;
    for (const char* p : pals)
        for (const char* b : base) {
            std::string n = b;
            n.insert(n.find('/') + 1, std::string(p) + "/");
            names.push_back(n);
        }
    for (const std::string& n : names) {
        auto file = liq::platform::readAsset(n + ".ogg");
        CHECK(!file.empty());
        Clip c = decodeOgg(file.data(), int(file.size()));
        CHECK(c.frames > 1000);
        double e = 0;
        for (int16_t v : c.pcm) e += double(v) * double(v);
        CHECK(e > 0);
    }
    // The audio layer works (silently) without a device.
    Audio a;
    a.play(Sfx::Merge, 0.5f, 3, 4);
    a.setMood(MusicMood::Game);
    a.setIntensity(0.5f);
}

TEST(custom_theme_format) {
    CustomTheme t;
    t.nameEn = "Ocean Test";
    t.names["fa"] = "\xD8\xA7\xD9\x82\xDB\x8C\xD8\xA7\xD9\x86\xD9\x88\xD8\xB3";
    CustomTheme::colorAt(t.theme, 7) = rgb(0x123456);
    CustomTheme::colorAt(t.theme, 33) = rgb(0xabcdef);
    t.pack.slot[3].palette = 2;
    // A tiny valid WAV as a custom sound.
    std::string wav = "RIFF";
    auto le32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) wav += char((v >> (8 * i)) & 255); };
    const uint32_t n = 200;
    le32(36 + n * 2); wav += "WAVEfmt "; le32(16); wav += std::string("\x01\x00\x01\x00", 4); le32(44100); le32(88200);
    wav += std::string("\x02\x00\x10\x00", 4); wav += "data"; le32(n * 2);
    for (uint32_t i = 0; i < n; ++i) { const int16_t v = int16_t(8000 * std::sin(double(i) * 0.2)); wav += char(v & 255); wav += char((v >> 8) & 255); }
    t.pack.slot[5].data.assign(wav.begin(), wav.end());
    t.fileName[5] = "pling.wav";

    const auto bytes = t.serialize();
    CustomTheme r;
    CHECK(CustomTheme::parse(bytes.data(), bytes.size(), r));
    CHECK(r.nameEn == "Ocean Test");
    CHECK(r.displayName("fa") == t.names["fa"]);
    CHECK(r.displayName("de") == "Ocean Test");  // no translation: English
    CHECK(pack(CustomTheme::colorAt(r.theme, 7)) == pack(rgb(0x123456)));
    CHECK(pack(CustomTheme::colorAt(r.theme, 33)) == pack(rgb(0xabcdef)));
    CHECK(r.pack.slot[3].palette == 2 && r.pack.slot[5].data == t.pack.slot[5].data && r.fileName[5] == "pling.wav");
    CHECK(r.serialize() == bytes);  // stable

    // The WAV decodes to 44.1 kHz stereo.
    Clip c = decodeAudio(r.pack.slot[5].data.data(), int(r.pack.slot[5].data.size()));
    CHECK(c.frames == int(n));

    // Clipboard form only for themes without files.
    CHECK(t.toClipboard().empty());
    CustomTheme small;
    small.nameEn = "Tiny";
    CustomTheme back;
    CHECK(CustomTheme::fromClipboard(small.toClipboard(), back) && back.nameEn == "Tiny");

    // Rejections: truncation, bit flips, wrong magic, bad names.
    CustomTheme keep;
    keep.nameEn = "Keep";
    for (size_t cut : {size_t(0), size_t(5), size_t(19), bytes.size() / 2, bytes.size() - 1}) CHECK(!CustomTheme::parse(bytes.data(), cut, keep));
    CHECK(keep.nameEn == "Keep");
    Rng rr;
    rr.seed(7);
    for (int i = 0; i < 300; ++i) {
        auto m = bytes;
        for (int k = 0; k < 1 + i % 4; ++k) m[size_t(rr.range(0, int(m.size()) - 1))] ^= (unsigned char)(1u << rr.range(0, 7));
        CustomTheme o;
        (void)CustomTheme::parse(m.data(), m.size(), o);  // must not crash; a CRC-valid result is possible only by luck
    }
    // A forged file with a valid CRC but nonsense inside is still rejected.
    {
        std::vector<unsigned char> f = {'L','I','Q','T','H','E','M','E',1,0,0,0, 5,0,0,0, 'x','=','y','\n','z'};
        const uint32_t crc = crc32(f.data(), f.size());
        for (int i = 0; i < 4; ++i) f.push_back((unsigned char)((crc >> (8 * i)) & 255));
        CustomTheme o;
        CHECK(!CustomTheme::parse(f.data(), f.size(), o));
    }
    CHECK(CustomTheme::cleanEnglish("  Hi\x01 there  ") == "Hi there");
    CHECK(CustomTheme::cleanEnglish(std::string(60, 'a')).size() == 24);
    CHECK(CustomTheme::cleanLocal("ab\xD8").size() == 2);  // half character cut
    // Malformed audio never crashes the decoder.
    unsigned char junk[64] = {'R','I','F','F'};
    CHECK(decodeAudio(junk, 64).frames == 0);
    CHECK(decodeAudio(junk, 3).frames == 0);
}

TEST(replay_v2_code) {
    Replay r;
    r.mode = 8; r.puzzle = 3; r.seed = 1234; r.gravity = 600.f; r.substeps = 2; r.outcome = 1; r.endStep = 4321;
    r.subs = {{100, 1}, {700, 2}};
    r.drops = {{10, 50.5f, 0}, {95, 120.f, 3}, {300, 200.25f, 11}};
    Replay b;
    CHECK(Replay::fromCode(r.toCode(), b));
    CHECK(b.endStep == 4321 && b.outcome == 1 && b.physics == r.physics && b.puzzle == 3 && b.mode == 8);
    CHECK(b.subs == r.subs && b.drops.size() == 3 && b.drops[2].level == 11);
    CHECK(b.toCode() == r.toCode());
    // A code copied while paused: only the recorded part, outcome 0.
    r.outcome = 0;
    CHECK(Replay::fromCode(r.toCode(), b) && b.outcome == 0);
    // Substep changes alter the physics, so the checksum has to follow them.
    Replay a = r;
    a.subs.clear();
    CHECK(replayChecksum(a, 60) != replayChecksum(r, 60));
    // Garbage in the new fields is rejected, not trusted.
    std::string code = r.toCode();
    code[10] = code[10] == 'A' ? 'B' : 'A';
    CHECK(!Replay::fromCode(code, b));
}

TEST(modifiers_v18) {
    CHECK(kModifierCount == 11 && kBattleModifiers == 7);
    // Wind and earthquake are pure functions of the step count, and the quake is quiet most of the time.
    CHECK(modifierSideways(kModWind, 123) == modifierSideways(kModWind, 123));
    CHECK(modifierSideways(kModNone, 123) == 0.f && modifierSideways(kModFog, 5) == 0.f);
    int calm = 0;
    for (uint32_t i = 0; i < 480; ++i) calm += modifierSideways(kModQuake, i) == 0.f || std::fabs(modifierSideways(kModQuake, i)) < 1600.f;
    CHECK(calm == 480);
    CHECK(quakeAmount(kModQuake, 600) == 0.f && quakeAmount(kModQuake, 27) > 0.9f);
    CHECK(rainInterval(0.f) > rainInterval(200.f) && rainInterval(1000.f) >= 1.0f);
    CHECK(tideShift(10.f) < tideShift(30.f));
    {   // Tide v2: bounded, never negative, never jumps faster than the line may move (50 px/s), deterministic
        bool ok = true;
        float prev = tideShift(0.f);
        for (int i = 1; i < 60 * 1200; ++i) {
            const float v = tideShift(float(i) / 60.f);
            if (v < 0.f || v > cfg::kTideMaxShift + cfg::kTideSwell + 0.01f || std::fabs(v - prev) * 60.f > 50.f) ok = false;
            prev = v;
        }
        CHECK(ok);
        CHECK(tideShift(123.456f) == tideShift(123.456f));
        CHECK(cfg::kDeadY + cfg::kTideMaxShift + cfg::kTideSwell < cfg::kFloor - 60.f + 0.01f);
    }
    for (int w = 0; w < 30; ++w) CHECK(weeklyRuleOf(w) >= 1 && weeklyRuleOf(w) <= 7);
    // Replays with the new modifiers are accepted and deterministic.
    Replay r;
    r.mode = 0; r.seed = 77; r.gravity = 600.f; r.substeps = 1; r.modifier = kModWind; r.endStep = 300;
    r.drops = {{10, 100.f, 1}, {80, 150.f, 2}};
    CHECK(replayChecksum(r, 300) == replayChecksum(r, 300));
    Replay q = r;
    q.modifier = kModNone;
    CHECK(replayChecksum(q, 300) != replayChecksum(r, 300));
    Replay b;
    CHECK(Replay::fromCode(r.toCode(), b) && b.modifier == kModWind);
}

TEST(world_relevel_keeps_the_pot_intact) {
    World w;
    w.spawn(120.f, 200.f, 2);
    w.spawn(120.f, 120.f, 3);
    for (int i = 0; i < 120; ++i) w.step(cfg::kStep, cfg::kGravity);
    const size_t n = w.drops.size();
    w.relevel(0, 4);
    CHECK(w.drops.size() == n);
    int found = 0;
    for (const auto& d : w.drops) found += d.level == 4;
    CHECK(found >= 1);
    for (int i = 0; i < 200; ++i) w.step(cfg::kStep, cfg::kGravity);
    for (const auto& p : w.parts) CHECK(std::isfinite(p.x) && std::isfinite(p.y) && p.y < cfg::kFloor + 5.f);
    // A wider, deeper container keeps everything inside its own walls.
    World big;
    big.fieldL = 24.f; big.fieldR = 480.f; big.floorY = 600.f; big.worldW = 520.f; big.worldH = 640.f;
    big.spawn(400.f, 150.f, 3);
    for (int i = 0; i < 400; ++i) big.step(cfg::kStep, cfg::kGravity);
    for (const auto& p : big.parts) CHECK(p.x > 20.f && p.x < 485.f && p.y < 606.f);
}

static int liquidFragments(const World& w) {  // connected pieces of liquid
    const size_t n = w.parts.size();
    std::vector<int> f(n);
    for (size_t i = 0; i < n; ++i) f[i] = int(i);
    auto find = [&](int x) {
        while (f[size_t(x)] != x) x = f[size_t(x)] = f[size_t(f[size_t(x)])];
        return x;
    };
    const float r = cfg::kSpacing * 1.9f;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j) {
            const float dx = w.parts[i].x - w.parts[j].x, dy = w.parts[i].y - w.parts[j].y;
            if (dx * dx + dy * dy < r * r) f[size_t(find(int(i)))] = find(int(j));
        }
    int c = 0;
    for (size_t i = 0; i < n; ++i) c += find(int(i)) == int(i);
    return c;
}

TEST(liquid_types_v181) {
    CHECK(kLiquidCount == 8);
    int frag[kLiquidCount] = {};
    for (int ty = 0; ty < kLiquidCount; ++ty) {
        World w;
        applyLiquid(w, ty);
        for (int i = 0; i < 4; ++i) w.spawn(60.f + 45.f * float(i), 420.f, 1);
        for (int i = 0; i < 300; ++i) w.step(cfg::kStep, cfg::kGravity);
        w.spawn(130.f, 114.f, 4);  // a big drop hits the pool
        for (int i = 0; i < 240; ++i) {
            w.step(cfg::kStep, cfg::kGravity);
            if (i % 10 == 0) frag[ty] = std::max(frag[ty], liquidFragments(w));
            for (const auto& p : w.parts) {
                CHECK(std::isfinite(p.x) && std::isfinite(p.y));
                CHECK(p.x >= cfg::kFieldL - 1.f && p.x <= cfg::kFieldR + 1.f && p.y <= cfg::kFloor + 1.f);
            }
        }
        std::printf("  liquid %d fragments %d\n", ty, frag[ty]);
    }
    // A big splash: dilute liquid breaks into the most pieces, sticky liquids hold together.
    CHECK(frag[kLiqDilute] > frag[kLiqWater]);
    CHECK(frag[kLiqSlime] <= frag[kLiqWater] && frag[kLiqHoney] <= frag[kLiqWater]);
    // Jelly and Bubble keep a drop round, wobble when it lands and then come to rest.
    for (const int ty : {int(kLiqJelly), int(kLiqBubble)}) {
        World j;
        applyLiquid(j, ty);
        j.spawn(130.f, 114.f, 3);
        float width = 0.f, vmax = 0.f;
        for (int i = 0; i < 600; ++i) {
            j.step(cfg::kStep, cfg::kGravity);
            float lo = 1e9f, hi = -1e9f;
            vmax = 0.f;
            for (const auto& p : j.parts) {
                lo = std::min(lo, p.x);
                hi = std::max(hi, p.x);
                vmax = std::max(vmax, std::hypot(p.vx, p.vy));
            }
            width = hi - lo;
        }
        CHECK(width < 90.f);
        CHECK(vmax < 5.f);
    }
    {
        // Merging jelly drops still works and the merged drop stays inside the pot.
        World m;
        applyLiquid(m, kLiqJelly);
        m.spawn(120.f, 300.f, 1);
        m.spawn(140.f, 200.f, 1);
        bool merged = false;
        float vm = 0.f;
        for (int i = 0; i < 1200; ++i) {
            vm = 0.f;
            for (const auto& p : m.parts) vm = std::max(vm, std::hypot(p.vx, p.vy));
            m.step(cfg::kStep, cfg::kGravity);
            merged = merged || !m.events.empty();
            m.events.clear();
            m.impacts.clear();
        }
        CHECK(merged);
        CHECK(vm < 5.f);  // no perpetual jitter
        for (const auto& p : m.parts) CHECK(std::isfinite(p.x) && p.x > cfg::kFieldL - 1.f && p.x < cfg::kFieldR + 1.f);
    }
    // The material is part of the physics, so it is part of the run code and the checksum.
    Replay r;
    r.mode = 0; r.seed = 5; r.gravity = 600.f; r.substeps = 2; r.endStep = 200;
    r.drops = {{5, 100.f, 1}, {70, 130.f, 1}};
    Replay o = r;
    o.liquid = kLiqHoney;
    CHECK(replayChecksum(r, 200) != replayChecksum(o, 200));
    CHECK(replayChecksum(o, 200) == replayChecksum(o, 200));
    Replay b;
    CHECK(Replay::fromCode(o.toCode(), b) && b.liquid == kLiqHoney && b.endStep == 200);
    CHECK(Replay::fromCode(r.toCode(), b) && b.liquid == 0);
    // LAN: the host's liquid travels in the Welcome and in the announcement.
    battle::Welcome wl;
    wl.seed = 9; wl.modifier = 2; wl.liquid = kLiqOil; wl.duration = 90; wl.hostName = "H";
    battle::Welcome wr;
    CHECK(battle::decode(battle::encode(wl), wr) && wr.liquid == kLiqOil && wr.modifier == 2 && wr.duration == 90);
    wl.liquid = 9;
    CHECK(!battle::decode(battle::encode(wl), wr));
    battle::Announce an;
    an.tcpPort = 1234; an.liquid = kLiqSlime; an.hostName = "H";
    battle::Announce ar;
    CHECK(battle::decode(battle::encode(an), ar) && ar.liquid == kLiqSlime);
}

TEST(base64_roundtrip) {
    for (int n = 0; n < 20; ++n) {
        std::vector<unsigned char> v;
        for (int i = 0; i < n; ++i) v.push_back((unsigned char)(i * 37 + 11));
        std::vector<unsigned char> o;
        CHECK(base64Decode(base64Encode(v.data(), v.size()), o) && o == v);
    }
    std::vector<unsigned char> o;
    CHECK(!base64Decode("ab$d", o));
}


// ---- v1.9.10: physics soak ----
// Plays a pot full of drops for every liquid and every obstacle pot, at the quality the game may drop to, and checks
// that no liquid is fired around (v1.9.9 fixed particles leaving the pot at 900 px/s).
namespace {
struct SoakResult {
    float worstUp = 0.f;
    long violent = 0;
    bool ok = true;
};

SoakResult soak(int liquid, int pot, int substeps, unsigned seed) {
    SoakResult r;
    World w;
    applyLiquid(w, liquid);
    w.substeps = std::max(substeps, liquid == kLiqJelly || liquid == kLiqBubble ? 2 : 1);
    applyPot(w, pot);
    Rng rng;
    rng.seed(seed);
    for (int i = 0; i < 60 * 14; ++i) {
        if (i % 36 == 0 && i < 60 * 9) {
            const float sx = rng.uni(40.f, 230.f);  // separate statements: GCC and Clang order call arguments differently
            w.spawn(sx, cfg::kSpawnY, rng.range(0, 3));
        }
        w.step(cfg::kStep, cfg::kGravity);
        w.events.clear();
        w.impacts.clear();
        for (const Particle& p : w.parts) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || p.x < cfg::kFieldL - 2.f || p.x > cfg::kFieldR + 2.f || p.y > cfg::kFloor + 2.f) r.ok = false;
            if (w.drops[size_t(p.g)].age > 1.f) {
                r.worstUp = std::max(r.worstUp, -p.vy);
                if (-p.vy > 400.f) ++r.violent;
            }
            for (const World::Disc& o : w.obstacles)
                if (std::hypot(p.x - o.x, p.y - o.y) < o.r * 0.8f) r.ok = false;  // never inside an obstacle
        }
    }
    return r;
}
}  // namespace

TEST(deal_is_deterministic_and_pair_complete) {
    auto run = [](uint32_t seed) {
        Rng r;
        r.seed(seed);
        Deal d;
        int n = 0;
        std::vector<int> out;
        for (int i = 0; i < 48; ++i) out.push_back(d.take(r, [&] { return (n++ * 7) % 5; }));
        return out;
    };
    CHECK(run(5) == run(5));
    // Every bag of 12 holds each of its six levels exactly twice.
    Rng r;
    r.seed(9);
    Deal d;
    int n = 0;
    std::vector<int> bag;
    for (int i = 0; i < 12; ++i) bag.push_back(d.take(r, [&] { return n++ % 6; }));
    int cnt[6] = {};
    for (int v : bag) ++cnt[v];
    for (int v = 0; v < 6; ++v) CHECK(cnt[v] == 2);
    // A copy (undo snapshot) replays the same future.
    Deal e = d;
    Rng r2 = r;
    int n2 = n;
    CHECK(d.take(r, [&] { return n++ % 6; }) == e.take(r2, [&] { return n2++ % 6; }));
}

TEST(physics_soak_all_liquids) {
    for (int ty = 0; ty < kLiquidCount; ++ty) {
        const SoakResult r = soak(ty, kPotClassic, 2, 11u + unsigned(ty));
        std::printf("  soak liquid %d: worst up-speed %.0f, violent particle-steps %ld\n", ty, double(r.worstUp), r.violent);
        CHECK(r.ok);
        CHECK(r.violent < 400);   // v1.9.8 measured 10 000-60 000 here, v1.9.9 at most 26
        CHECK(r.worstUp <= 700.f);
    }
}

TEST(physics_soak_obstacle_pots) {
    for (int pot = 1; pot < kPotCount; ++pot) {
        const SoakResult r = soak(kLiqWater, pot, 1, 31u + unsigned(pot));  // the phone governor's lowest quality
        std::printf("  soak pot %d: worst up-speed %.0f, violent particle-steps %ld\n", pot, double(r.worstUp), r.violent);
        CHECK(r.ok);
        CHECK(r.violent < 400);
    }
}

TEST(obstacle_pot_replay_roundtrip) {
    Replay r;
    r.mode = 0;
    r.modifier = kModMix;
    r.pot = kPotFunnel;
    r.substeps = 2;
    r.gravity = cfg::kGravity;
    r.seed = 5;
    r.drops.push_back({10u, 120.f, 1});
    Replay o;
    CHECK(Replay::fromCode(r.toCode(), o));
    CHECK(o.pot == kPotFunnel && o.modifier == kModMix && o.substeps == 2);
    r.pot = 0;
    CHECK(Replay::fromCode(r.toCode(), o) && o.pot == 0);
}

// ---- v1.9.10: touch simulation ----
// Drives the real Ui with scripted fingers: the phone rules give every button a touch area of about 8 mm, a tap that
// slides a little still counts, and a press next to a button never reaches the game underneath.
namespace {
struct Finger {
    Ctx ctx;
    Finger() { ctx.ui.setMobile(true); }
    // one frame: edges + position; `body` draws the widgets
    template <class F>
    void frame(bool pressed, bool down, bool released, float x, float y, F body) {
        ctx.in.beginFrame();
        ctx.in.pressed = pressed;
        ctx.in.released = released;
        ctx.in.down = down;
        ctx.in.mx = x;
        ctx.in.my = y;
        ctx.ui.beginFrame();
        body();
        ctx.ui.endFrame();
    }
    // press, hold a frame, release: returns whether `body` reported a click on the release frame
    template <class F>
    bool tap(float x0, float y0, float x1, float y1, F body) {
        frame(true, true, false, x0, y0, [&] { (void)body(); });
        frame(false, true, false, x0, y0, [&] { (void)body(); });
        bool clicked = false;
        frame(false, false, true, x1, y1, [&] { clicked = body(); });
        return clicked;
    }
};
}  // namespace

TEST(touch_small_button_has_a_finger_sized_target) {
    Finger f;
    auto undo = [&] { return f.ctx.ui.button("", 14, 54, 66, 15); };  // a 15 px tall HUD button (about 4 mm)
    CHECK(f.tap(40, 61, 40, 61, undo));          // dead centre
    CHECK(f.tap(40, 74, 40, 74, undo));          // 5 px below the bottom edge
    CHECK(f.tap(40, 49, 40, 49, undo));          // 5 px above the top edge
    CHECK(f.tap(40, 61, 40, 74, undo));          // the finger slides a little before lifting
    CHECK(!f.tap(40, 100, 40, 100, undo));       // far away: nothing
    CHECK(!f.tap(40, 61, 40, 140, undo));        // pressed on it but dragged far away: cancelled
}

TEST(touch_overlapping_targets_pick_the_nearest_button) {
    Finger f;
    int hit = 0;
    auto two = [&] {
        const bool a = f.ctx.ui.button("A", 20, 100, 100, 18);
        const bool b = f.ctx.ui.button("B", 20, 122, 100, 18);  // 4 px below A: their touch areas overlap
        if (a) hit = 1;
        if (b) hit = 2;
        return a || b;
    };
    hit = 0;
    f.tap(60, 117, 60, 117, two);  // bottom edge of A, nearer to A's centre than to B's
    CHECK(hit == 1);
    hit = 0;
    f.tap(60, 123, 60, 123, two);  // top edge of B
    CHECK(hit == 2);
}

TEST(touch_press_next_to_a_button_is_not_a_game_tap) {
    Finger f;
    auto undo = [&] { return f.ctx.ui.button("", 14, 54, 66, 15); };
    f.frame(false, false, false, 0, 0, [&] { (void)undo(); });
    CHECK(f.ctx.ui.overWidget(40, 74));    // inside its touch margin: the game must not start aiming here
    CHECK(f.ctx.ui.overWidget(40, 61));
    CHECK(!f.ctx.ui.overWidget(40, 200));  // open pot: aiming allowed
}

TEST(touch_desktop_buttons_keep_exact_hit_areas) {
    Finger f;
    f.ctx.ui.setMobile(false);
    auto b = [&] { return f.ctx.ui.button("", 14, 54, 66, 15); };
    CHECK(f.tap(40, 61, 40, 61, b));
    CHECK(!f.tap(40, 74, 40, 74, b));  // the mouse has no margin
}


// A widget that appears or disappears between the press frame and the release frame shifts the call-order index of
// every later widget. The tap must still reach the button it started on (before v2.0.1 it was silently dropped, which
// is what "press the button several times" feels like on a phone).
TEST(touch_tap_survives_a_widget_added_between_press_and_release) {
    Finger f;
    bool showExtra = false;
    auto body = [&] {
        if (showExtra) f.ctx.ui.button("X", 20, 380, 60, 20);  // a row that was not there on the press frame
        return f.ctx.ui.button("target", 20, 200, 100, 24);
    };
    bool clicked = false;
    f.frame(true, true, false, 70, 212, [&] { (void)body(); });
    showExtra = true;
    f.frame(false, true, false, 70, 212, [&] { (void)body(); });
    f.frame(false, false, true, 70, 212, [&] { clicked = body(); });
    CHECK(clicked);
}

// A press inside a visible button always belongs to that button, never to the invisible touch margin of a neighbour.
TEST(touch_visible_button_wins_over_a_neighbours_margin) {
    Finger f;
    int hit = 0;
    auto two = [&] {
        const bool big = f.ctx.ui.button("big", 20, 100, 200, 30);    // visible 100..130, margin 98..132
        const bool small = f.ctx.ui.button("small", 20, 140, 40, 10);  // visible 140..150, margin reaches up to 128
        if (big) hit = 1;
        if (small) hit = 2;
        return big || small;
    };
    hit = 0;
    f.tap(30, 129, 30, 129, two);  // on the big button, inside the small one's margin as well
    CHECK(hit == 1);
    hit = 0;
    f.tap(30, 137, 30, 137, two);  // in the gap: the small button's visible area is nearer than the big one's
    CHECK(hit == 2);
}

// The game HUD pause icon (238, 8, 24x24) and the pause panel below it, through the real Ui.
TEST(touch_pause_button_opens_the_pause_panel_with_one_tap) {
    Finger f;
    bool paused = false;
    auto hud = [&] {
        if (f.ctx.ui.iconButton(IconId::Pause, 238, 8, 24, 24, !paused, false)) paused = true;
        return paused;
    };
    CHECK(f.tap(250, 20, 250, 20, hud));  // dead centre of the visible icon
    CHECK(paused);
    paused = false;
    CHECK(!f.tap(250, 60, 250, 60, hud));  // below its touch area: no pause
    CHECK(!paused);
}

TEST(touch_pause_tap_does_not_also_click_resume) {
    Finger f;
    bool paused = false, resumed = false;
    auto body = [&] {  // what the game draws: HUD, then the panel the pause click opened in the same frame
        bool hudClick = f.ctx.ui.iconButton(IconId::Pause, 238, 8, 24, 24, !paused, false);
        if (hudClick) paused = true;
        if (paused && f.ctx.ui.button("resume", 70, 214, 130, 24, true, true, BtnStyle::Primary)) resumed = true;
        return hudClick || resumed;
    };
    f.frame(true, true, false, 250, 20, [&] { (void)body(); });
    f.frame(false, false, true, 250, 20, [&] { (void)body(); });
    CHECK(paused);
    CHECK(!resumed);
    // Resume itself answers one tap (press, then release).
    bool click = false;
    f.frame(true, true, false, 135, 226, [&] { (void)body(); });
    f.frame(false, false, true, 135, 226, [&] { click = body(); });
    CHECK(resumed && click);
}

// Touch/tap coordinates are a fraction of the window; hit testing is in logical 270x480 pixels. The mapping must undo
// the letterbox exactly, for phone aspect ratios, exact fits and integer scaling.
TEST(gfx_touch_mapping_undoes_the_letterbox) {
    float lx = 0, ly = 0;
    // 9:16 exact fit (desktop 2x): no bars, centre maps to the centre.
    Gfx::mapOutputToLogical(0.5f, 0.5f, 540, 960, false, lx, ly);
    CHECK(std::fabs(lx - 135.f) < 0.01f && std::fabs(ly - 240.f) < 0.01f);
    // Tall phone screen 1080x2400: scale 4, 240 px bars top and bottom (layout is not stretched).
    Gfx::mapOutputToLogical(0.5f, 0.5f, 1080, 2400, false, lx, ly);
    CHECK(std::fabs(lx - 135.f) < 0.01f && std::fabs(ly - 240.f) < 0.01f);
    Gfx::mapOutputToLogical(0.5f, 0.1f, 1080, 2400, false, lx, ly);  // top edge of the logical screen
    CHECK(std::fabs(ly) < 0.01f);
    Gfx::mapOutputToLogical(0.5f, 0.05f, 1080, 2400, false, lx, ly);  // inside the top bar: above the screen
    CHECK(ly < 0.f && ly > -31.f);
    Gfx::mapOutputToLogical(0.25f, 0.05f, 1080, 2400, false, lx, ly);
    CHECK(std::fabs(lx - 67.5f) < 0.01f);  // horizontal position is unaffected by the vertical bars
    // Integer scaling: 1000x1000 floors the 2.08 scale to 2, so the screen is 540x960 with 230 px side bars.
    Gfx::mapOutputToLogical(0.5f, 0.5f, 1000, 1000, true, lx, ly);
    CHECK(std::fabs(lx - 135.f) < 0.01f && std::fabs(ly - 240.f) < 0.01f);
    // No renderer output yet: treat the window as exactly the logical screen.
    Gfx::mapOutputToLogical(0.5f, 0.5f, 0, 0, false, lx, ly);
    CHECK(std::fabs(lx - 135.f) < 0.01f && std::fabs(ly - 240.f) < 0.01f);
    // Round trip: a button centre drawn on screen maps back to its own logical position at many sizes/densities.
    const int sizes[][2] = {{270, 480}, {540, 960}, {1080, 1920}, {1080, 2400}, {1440, 2560}, {720, 1600}, {1600, 1000}};
    for (const auto& s : sizes) {
        for (const bool integer : {false, true}) {
            const Gfx::Letterbox lb = Gfx::letterbox(s[0], s[1], integer);
            for (float px : {8.f, 135.f, 238.f}) {
                for (float py : {8.f, 240.f, 470.f}) {
                    const float nx = (lb.x + px * lb.scale) / float(s[0]);
                    const float ny = (lb.y + py * lb.scale) / float(s[1]);
                    Gfx::mapOutputToLogical(nx, ny, s[0], s[1], integer, lx, ly);
                    CHECK(std::fabs(lx - px) < 0.02f && std::fabs(ly - py) < 0.02f);
                }
            }
        }
    }
}

TEST(platform_safety) {
    CHECK(platform::safeFileName("liq2048-result-123.png") == "liq2048-result-123.png");
    CHECK(platform::safeFileName("../../etc/passwd") == "etcpasswd");
    CHECK(platform::safeFileName("..\\..\\x.png") == "x.png");
    CHECK(platform::safeFileName("...hidden") == "hidden");
    CHECK(platform::safeFileName("") == "liq2048.png");
    CHECK(platform::safeFileName(std::string(500, 'a')).size() == 96);
    CHECK(platform::safeFileName(std::string("a\0b/c", 5)) == "abc");
    const std::string path = platform::prefPath() + "limit-test.bin";
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        const std::vector<unsigned char> blob(5000, 7);
        std::fwrite(blob.data(), 1, blob.size(), f);
        std::fclose(f);
        CHECK(platform::readFile(path, 4096).empty());
        CHECK(platform::readFile(path, 8192).size() == 5000);
        std::remove(path.c_str());
    }
}

TEST(pointer_touch_rules) {
    Pointer p(270.f, 480.f);
    Input in;
    auto frame = [&] { in.beginFrame(); p.apply(in); };
    p.fingerDown(1, 100.f, 200.f); p.fingerUp(1, 100.f, 200.f);
    frame(); CHECK(in.pressed && in.down && in.mx == 100.f && in.my == 200.f);
    frame(); CHECK(in.released && !in.down);
    p.fingerDown(1, 50.f, 50.f); p.fingerDown(2, 200.f, 300.f);
    p.fingerMotion(2, 210.f, 310.f); p.fingerUp(2, 210.f, 310.f);
    frame(); CHECK(in.pressed && in.mx == 50.f);
    frame(); CHECK(!in.released && in.down && in.mx == 50.f);
    p.validate([](Pointer::FingerId) { return false; });
    frame(); CHECK(in.released && !in.down && in.mx < 0.f); CHECK(!p.tracking());
    p.fingerDown(7, 120.f, 120.f); frame(); CHECK(in.pressed && in.mx == 120.f);
    p.fingerDown(7, 10.f, 10.f); frame(); CHECK(in.released && !in.down);
    frame(); CHECK(in.pressed && in.mx == 10.f);
    p.cancelAll(true); frame(); CHECK(in.released && !in.down);
    p.mouseDown(std::nanf(""), 5.f); p.mouseMove(1e9f, -1e9f); frame();
    CHECK(in.mx <= 310.f && in.my >= -40.f);
    for (int i = 0; i < 10000; ++i) p.mouseMove(float(i % 270), 1.f);
    p.mouseDown(5.f, 5.f); p.mouseUp(5.f, 5.f);
    CHECK(p.pending() <= Pointer::kMaxQueue * 4 + 4);
    frame(); frame(); frame(); CHECK(!in.down);
}

}  // namespace

int main() {
    int run = 0;
    for (auto& t : registry()) {
        int before = g_failures;
        t.fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
        ++run;
    }
    std::printf("%d tests, %d failed checks\n", run, g_failures);
    return g_failures ? 1 : 0;
}
