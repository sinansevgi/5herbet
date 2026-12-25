// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_timers.h"

#include <cstdio>
#include <cstring>

namespace hb::time {

using namespace hb::json;

static constexpr int kSchema = 1;

static cJSON *child(cJSON *obj, const char *key) { return cJSON_GetObjectItemCaseSensitive(obj, key); }

// The object at `key`, created if missing (or replacing a non-object).
static cJSON *object(cJSON *root, const char *key)
{
    cJSON *o = child(root, key);
    if (o != nullptr && cJSON_IsObject(o)) return o;
    if (o != nullptr) cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    return cJSON_AddObjectToObject(root, key);
}

static int64_t instant(const cJSON *obj, const char *key)
{
    int64_t t = 0;
    return parseInstant(str(obj, key, nullptr), &t) ? t : 0;
}

static void setInstant(cJSON *obj, const char *key, int64_t utc)
{
    if (utc == 0) {
        setStr(obj, key, nullptr);
        cJSON_AddNullToObject(obj, key);
        return;
    }
    char buf[24];
    formatInstant(buf, sizeof buf, utc);
    setStr(obj, key, buf);
}

static void setNullable(cJSON *obj, const char *key, int32_t v)
{
    remove(obj, key);
    if (v < 0) cJSON_AddNullToObject(obj, key);
    else cJSON_AddNumberToObject(obj, key, v);
}

static int32_t clampMin(int64_t v, int32_t lo, int32_t hi, int32_t def)
{
    return v < lo || v > hi ? def : (int32_t)v;
}

int32_t Countdown::remaining(int64_t now) const
{
    if (paused()) return pausedS;
    if (!running()) return lengthS;
    const int64_t r = endUtc - now;
    return r < 0 ? 0 : (int32_t)r;
}

int32_t Pomodoro::phaseLengthS(Phase p) const
{
    switch (p) {
        case Phase::Work: return workMin * 60;
        case Phase::Break: return breakMin * 60;
        case Phase::LongBreak: return longMin * 60;
        default: return 0;
    }
}

int32_t Pomodoro::remaining(int64_t now) const
{
    if (phase == Phase::Off) return phaseLengthS(Phase::Work);
    if (pausedS >= 0) return pausedS;
    const int64_t r = endUtc - now;
    return r < 0 ? 0 : (int32_t)r;
}

const char *pomodoroPhaseName(Pomodoro::Phase p)
{
    switch (p) {
        case Pomodoro::Phase::Work: return "Work";
        case Pomodoro::Phase::Break: return "Break";
        case Pomodoro::Phase::LongBreak: return "Long break";
        default: return "Off";
    }
}

static Pomodoro::Phase phaseOf(const char *s)
{
    if (std::strcmp(s, "work") == 0) return Pomodoro::Phase::Work;
    if (std::strcmp(s, "break") == 0) return Pomodoro::Phase::Break;
    if (std::strcmp(s, "long") == 0) return Pomodoro::Phase::LongBreak;
    return Pomodoro::Phase::Off;
}

static const char *phaseKey(Pomodoro::Phase p)
{
    static const char *const k[] = {"off", "work", "break", "long"};
    return k[(int)p];
}

// ---- load / save ------------------------------------------------------------------------

void TimeState::clear()
{
    root_.reset(cJSON_CreateObject());
    cJSON_AddNumberToObject(root_.get(), "schema", kSchema);
    world = WorldPrefs{};
    countdown = Countdown{};
    pomodoro = Pomodoro{};
    stopwatch = Stopwatch{};
    dirty = false;
    readOnly = false;
}

Load TimeState::load(const char *text, size_t len)
{
    clear();
    Doc doc = parse(text, len);
    if (!doc || !cJSON_IsObject(doc.get())) return Load::Malformed;
    const int64_t sc = schema(doc.get());
    if (sc > kSchema) {
        readOnly = true;
        return Load::NewerSchema;
    }
    if (sc < 1) return Load::Malformed;
    root_ = std::move(doc);
    cJSON *root = root_.get();

    const cJSON *w = child(root, "world");
    copyUtf8(world.home, sizeof world.home, str(w, "home", ""));
    copyUtf8(world.city, sizeof world.city, str(w, "city", ""));
    const cJSON *p;
    cJSON_ArrayForEach(p, array(w, "pinned"))
    {
        if (world.pinnedCount < kMaxPinned && cJSON_IsString(p))
            copyUtf8(world.pinned[world.pinnedCount++], kSlugLen, p->valuestring);
    }

    const cJSON *c = child(root, "countdown");
    countdown.lengthS = clampMin(num(c, "length", 600), 1, 24 * 3600 * 4, 600);
    countdown.endUtc = instant(c, "end");
    countdown.pausedS = clampMin(num(c, "paused", -1), 0, 24 * 3600 * 4, -1);
    countdown.lastFired = instant(c, "lastFired");

    const cJSON *po = child(root, "pomodoro");
    pomodoro.phase = phaseOf(str(po, "phase", "off"));
    pomodoro.session = clampMin(num(po, "session", 1), 1, 1000, 1);
    pomodoro.endUtc = instant(po, "end");
    pomodoro.pausedS = clampMin(num(po, "paused", -1), 0, 24 * 3600, -1);
    pomodoro.workMin = clampMin(num(po, "work", 25), 1, 240, 25);
    pomodoro.breakMin = clampMin(num(po, "break", 5), 1, 120, 5);
    pomodoro.longMin = clampMin(num(po, "long", 15), 1, 240, 15);
    pomodoro.every = clampMin(num(po, "every", 4), 1, 12, 4);
    pomodoro.today = clampMin(num(po, "today", 0), 0, 1000, 0);
    parseDate(str(po, "todayDate", ""), &pomodoro.todayDate);
    pomodoro.lastFired = instant(po, "lastFired");
    if (pomodoro.phase == Pomodoro::Phase::Off) pomodoro.endUtc = 0;

    const cJSON *sw = child(root, "stopwatch");
    stopwatch.startMs = num(sw, "startMs", 0);
    stopwatch.accMs = num(sw, "ms", 0);
    cJSON_ArrayForEach(p, array(sw, "laps"))
    {
        if ((int)stopwatch.laps.size() < kMaxLaps && cJSON_IsNumber(p)) stopwatch.laps.push_back((int32_t)p->valuedouble);
    }
    return Load::Ok;
}

Text TimeState::save()
{
    cJSON *root = root_.get();
    cJSON *w = object(root, "world");
    setStr(w, "home", world.home);
    setStr(w, "city", world.city);
    cJSON *pins = cJSON_CreateArray();
    for (int i = 0; pins != nullptr && i < world.pinnedCount; ++i)
        cJSON_AddItemToArray(pins, cJSON_CreateString(world.pinned[i]));
    if (child(w, "pinned") != nullptr) cJSON_ReplaceItemInObjectCaseSensitive(w, "pinned", pins);
    else cJSON_AddItemToObject(w, "pinned", pins);

    cJSON *c = object(root, "countdown");
    setNum(c, "length", countdown.lengthS);
    setInstant(c, "end", countdown.endUtc);
    setNullable(c, "paused", countdown.pausedS);
    setInstant(c, "lastFired", countdown.lastFired);

    cJSON *po = object(root, "pomodoro");
    setStr(po, "phase", phaseKey(pomodoro.phase));
    setNum(po, "session", pomodoro.session);
    setInstant(po, "end", pomodoro.endUtc);
    setNullable(po, "paused", pomodoro.pausedS);
    setNum(po, "work", pomodoro.workMin);
    setNum(po, "break", pomodoro.breakMin);
    setNum(po, "long", pomodoro.longMin);
    setNum(po, "every", pomodoro.every);
    setNum(po, "today", pomodoro.today);
    char d[16] = {};
    if (pomodoro.todayDate.valid()) formatDateIso(d, sizeof d, pomodoro.todayDate);
    setStr(po, "todayDate", d);
    setInstant(po, "lastFired", pomodoro.lastFired);

    cJSON *sw = object(root, "stopwatch");
    setNum(sw, "startMs", (double)stopwatch.startMs);
    setNum(sw, "ms", (double)stopwatch.accMs);
    setBool(sw, "running", stopwatch.running());
    cJSON *laps = cJSON_CreateArray();
    for (size_t i = 0; laps != nullptr && i < stopwatch.laps.size(); ++i)
        cJSON_AddItemToArray(laps, cJSON_CreateNumber(stopwatch.laps[i]));
    if (child(sw, "laps") != nullptr) cJSON_ReplaceItemInObjectCaseSensitive(sw, "laps", laps);
    else cJSON_AddItemToObject(sw, "laps", laps);
    return print(root);
}

// ---- commands -----------------------------------------------------------------------------

void countdownStart(TimeState &s, int32_t lengthS, int64_t now)
{
    Countdown &c = s.countdown;
    c.lengthS = lengthS < 1 ? 1 : lengthS;
    c.endUtc = now + c.lengthS;
    c.pausedS = -1;
    // Its end has not been seen: a restart may ring at an instant equal to an
    // earlier end only if it is later than lastFired (always, going forward).
    s.dirty = true;
}

void countdownPause(TimeState &s, int64_t now)
{
    Countdown &c = s.countdown;
    if (c.running()) {
        c.pausedS = c.remaining(now);
        c.endUtc = 0;
    } else if (c.paused()) {
        c.endUtc = now + (c.pausedS > 0 ? c.pausedS : 1);
        c.pausedS = -1;
    } else {
        return;
    }
    s.dirty = true;
}

void countdownReset(TimeState &s)
{
    s.countdown.endUtc = 0;
    s.countdown.pausedS = -1;
    s.dirty = true;
}

void pomodoroStart(TimeState &s, int64_t now, const LocalDate &today)
{
    Pomodoro &p = s.pomodoro;
    if (p.todayDate != today) {
        p.todayDate = today;
        p.today = 0;
    }
    p.phase = Pomodoro::Phase::Work;
    p.session = p.today + 1;
    p.endUtc = now + p.phaseLengthS(Pomodoro::Phase::Work);
    p.pausedS = -1;
    s.dirty = true;
}

void pomodoroPause(TimeState &s, int64_t now)
{
    Pomodoro &p = s.pomodoro;
    if (p.phase == Pomodoro::Phase::Off) return;
    if (p.pausedS < 0) {
        p.pausedS = p.remaining(now);
        p.endUtc = 0;
    } else {
        p.endUtc = now + (p.pausedS > 0 ? p.pausedS : 1);
        p.pausedS = -1;
    }
    s.dirty = true;
}

void pomodoroStop(TimeState &s)
{
    s.pomodoro.phase = Pomodoro::Phase::Off;
    s.pomodoro.endUtc = 0;
    s.pomodoro.pausedS = -1;
    s.dirty = true;
}

void stopwatchToggle(TimeState &s, int64_t nowMs)
{
    Stopwatch &w = s.stopwatch;
    if (w.running()) {
        w.accMs += nowMs - w.startMs;
        w.startMs = 0;
    } else {
        w.startMs = nowMs > 0 ? nowMs : 1;
    }
    s.dirty = true;
}

void stopwatchLap(TimeState &s, int64_t nowMs)
{
    Stopwatch &w = s.stopwatch;
    if (!w.running()) return;
    int64_t before = 0;
    for (int32_t l : w.laps) before += l;
    const int64_t lap = w.elapsedMs(nowMs) - before;
    if ((int)w.laps.size() >= kMaxLaps) w.laps.erase(w.laps.begin());
    w.laps.push_back((int32_t)(lap < 0 ? 0 : lap));
    s.dirty = true;
}

void stopwatchReset(TimeState &s)
{
    Stopwatch &w = s.stopwatch;
    if (w.running()) return;
    w.accMs = 0;
    w.laps.clear();
    s.dirty = true;
}

bool worldPinned(const TimeState &s, const char *slug)
{
    for (int i = 0; i < s.world.pinnedCount; ++i)
        if (std::strcmp(s.world.pinned[i], slug) == 0) return true;
    return false;
}

void worldPin(TimeState &s, const char *slug)
{
    WorldPrefs &w = s.world;
    for (int i = 0; i < w.pinnedCount; ++i) {
        if (std::strcmp(w.pinned[i], slug) != 0) continue;
        for (int k = i; k + 1 < w.pinnedCount; ++k) std::memcpy(w.pinned[k], w.pinned[k + 1], kSlugLen);
        --w.pinnedCount;
        s.dirty = true;
        return;
    }
    if (w.pinnedCount == kMaxPinned) return;
    copyUtf8(w.pinned[w.pinnedCount++], kSlugLen, slug);
    s.dirty = true;
}

// ---- the decision ---------------------------------------------------------------------------

static void emit(const char *id, const char *title, int64_t due, int64_t now, TickResult *out)
{
    Fired f;
    f.kind = Fired::Kind::Timer;
    copyUtf8(f.id, sizeof f.id, id);
    copyUtf8(f.title, sizeof f.title, title);
    f.due = due;
    f.event = due;
    (now - due <= kLateLimitS ? out->ring : out->missed).push_back(f);
}

void timerTick(TimeState &s, int64_t now, bool trusted, const LocalDate &today, TickResult *out)
{
    if (!trusted) return;  // nothing is decided on an untrusted clock (LESSONS H42)
    Countdown &c = s.countdown;
    if (c.running() && c.endUtc <= now) {
        if (c.endUtc > c.lastFired) {
            char t[48];
            const int32_t m = c.lengthS / 60, sec = c.lengthS % 60;
            if (sec == 0) snprintf(t, sizeof t, "Countdown %ld min", (long)m);
            else snprintf(t, sizeof t, "Countdown %ld:%02ld", (long)m, (long)sec);
            emit("countdown", t, c.endUtc, now, out);
            c.lastFired = c.endUtc;
        }
        c.endUtc = 0;  // finished: idle again
        s.dirty = true;
    }
    Pomodoro &p = s.pomodoro;
    while (p.phase != Pomodoro::Phase::Off && p.endUtc != 0 && p.endUtc <= now) {
        const int64_t due = p.endUtc;
        const Pomodoro::Phase ended = p.phase;
        s.dirty = true;
        if (due <= p.lastFired) {  // seen already (a clock jump back and forth)
            pomodoroStop(s);
            break;
        }
        p.lastFired = due;
        if (now - due > kLateLimitS) {
            // Missed (the device was off): summarised, and the cycle stops.
            emit("pomodoro", "Pomodoro stopped while you were away", due, now, out);
            pomodoroStop(s);
            break;
        }
        Pomodoro::Phase next;
        char t[64];
        if (ended == Pomodoro::Phase::Work) {
            if (p.todayDate != today) {
                p.todayDate = today;
                p.today = 0;
            }
            ++p.today;
            next = p.session % p.every == 0 ? Pomodoro::Phase::LongBreak : Pomodoro::Phase::Break;
            snprintf(t, sizeof t, "Work done - %s %ld min", next == Pomodoro::Phase::LongBreak ? "long break" : "break",
                     (long)(p.phaseLengthS(next) / 60));
        } else {
            next = Pomodoro::Phase::Work;
            ++p.session;
            snprintf(t, sizeof t, "Break over - work %ld min", (long)p.workMin);
        }
        emit("pomodoro", t, due, now, out);
        p.phase = next;
        p.endUtc = due + p.phaseLengthS(next);
    }
}

int64_t timerNextDue(const TimeState &s, int64_t now)
{
    (void)now;
    int64_t next = 0;
    for (int64_t t : {s.countdown.endUtc, s.pomodoro.phase != Pomodoro::Phase::Off ? s.pomodoro.endUtc : 0})
        if (t != 0 && (next == 0 || t < next)) next = t;
    return next;
}

}  // namespace hb::time
