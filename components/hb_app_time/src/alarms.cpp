// Time: the Alarms view and the alarm dialog (docs/apps/time.md "Alarms",
// "Alarm dialog"). The dialog edits a draft; OK applies it in one mutation.

#include <cstdio>
#include <cstring>
#include <new>

#include "hb_dialog.h"
#include "hb_keymap.h"
#include "time_ui.h"

namespace hb::app::time {

using namespace hb::keymap;
using namespace hb::time;

static const char *const kToneNames[kTones] = {"Chime", "Bell", "Beeps", "Rising"};
static const uint8_t kPresetDays[] = {0, 0x7F, 0x3E, 0x41};  // once, every day, weekdays, weekends
static const char *const kRepeatNames[] = {"Once", "Every day", "Weekdays", "Weekends", "Pick days"};

static AlarmDraft *s_draft = nullptr;
static char s_id[24];
static bool s_new = true;
static int s_repeat = 0;  // index into kRepeatNames
static bool s_focusRepeat = false;  // after a rebuild by the Repeat choice
// A once-alarm's date follows its time (the next day that time comes round)
// until the user sets the date by hand.
static bool s_dateTouched = false;

// The next time the alarm rings after `now`, or 0.
static int64_t nextRing(const AlarmRow &a, int64_t now)
{
    if (!a.enabled) return 0;
    if (a.days == 0) {
        const int64_t t = localToUtc(a.date.year, a.date.month, a.date.day, a.time / 60, a.time % 60, 0, g.home);
        return t > now ? t : 0;
    }
    for (int k = 0; k <= 7; ++k) {
        const LocalDate d = addDays(g.today, k);
        if (!(a.days & (1u << weekday(d)))) continue;
        const int64_t t = localToUtc(d.year, d.month, d.day, a.time / 60, a.time % 60, 0, g.home);
        if (t > now) return t;
    }
    return 0;
}

static void repeatText(const AlarmRow &a, char *buf, size_t len)
{
    switch (a.days) {
        case 0: {
            static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            snprintf(buf, len, "Once - %s %d %s", dayName(weekday(a.date)), a.date.day,
                     a.date.valid() ? kMonths[a.date.month - 1] : "");
            return;
        }
        case 0x7F: snprintf(buf, len, "Every day"); return;
        case 0x3E: snprintf(buf, len, "Weekdays"); return;
        case 0x41: snprintf(buf, len, "Weekends"); return;
        default: break;
    }
    static const char *const kShort[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    buf[0] = '\0';
    for (int i = 1; i <= 7; ++i) {  // Monday first
        if (!(a.days & (1u << (i % 7)))) continue;
        strncat(buf, kShort[i % 7], len - strlen(buf) - 1);
        strncat(buf, " ", len - strlen(buf) - 1);
    }
}

// ---- the view ------------------------------------------------------------------------------

void buildAlarms(lv_obj_t *parent)
{
    const int w = lv_obj_get_content_width(g.root), h = lv_obj_get_content_height(g.root);
    lv_obj_t *col = plainBox(parent);
    lv_obj_set_pos(col, 16, 8);
    lv_obj_set_size(col, w - 32, h - 16);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 4, 0);
    lv_obj_add_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(col, LV_DIR_VER);
    hb::theme::scrollable(col);
    label(col, "Alarms", Font::Heading);

    // The next ring, in words.
    int64_t next = 0;
    for (const AlarmRow &a : *g.alarms) {
        const int64_t t = nextRing(a, g.now);
        if (t != 0 && (next == 0 || t < next)) next = t;
    }
    char buf[96];
    if (next != 0) {
        const int64_t l = next + tzOffset(g.home, next);
        const int64_t days = l >= 0 ? l / 86400 : (l - 86399) / 86400;
        char hm[16];
        fmtTime(hm, sizeof hm, (WallMinutes)((l - days * 86400) / 60));
        const int64_t in = (next - g.now + 59) / 60;
        snprintf(buf, sizeof buf, "Next: %s %s, in %lld h %02lld min", dayName(weekday(LocalDate::fromDays(days))), hm,
                 (long long)(in / 60), (long long)(in % 60));
    } else {
        snprintf(buf, sizeof buf, g.alarms->empty() ? "No alarms yet." : "No alarm is on.");
    }
    label(col, buf, Font::Body, true);
    if (!g.trusted) label(col, "The clock is not set: alarms will not ring until it is.", Font::Body, true);

    if (g.alarms->empty()) {
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, w - 32, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 8, 0);
        label(o, "Ctrl+N (or New alarm) adds one.", Font::Body, true);
        g_focus->add(o, kNoAlarm);
    }
    for (size_t i = 0; i < g.alarms->size(); ++i) {
        const AlarmRow &a = (*g.alarms)[i];
        lv_obj_t *row = plainBox(col);
        lv_obj_set_size(row, w - 32, 76);
        lv_obj_set_style_pad_hor(row, 10, 0);
        lv_obj_t *box = hb::widgets::checkbox(row, a.enabled, 30);
        lv_obj_align(box, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            box,
            [](lv_event_t *e) {
                const size_t k = (size_t)(intptr_t)lv_event_get_user_data(e);
                g_focus->focus(g_focus->find(kAlarm, (int)k));
                toggleFocusedAlarm();
            },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        fmtTime(buf, sizeof buf, a.time);
        lv_obj_t *t = label(row, buf, Font::Hero, !a.enabled);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 50, 0);
        lv_obj_t *l = label(row, a.label, Font::Title, !a.enabled);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 260, -14);
        repeatText(a, buf, sizeof buf);
        lv_obj_t *rp = label(row, buf, Font::Body, true);
        lv_obj_align(rp, LV_ALIGN_LEFT_MID, 260, 18);
        char right[48];
        snprintf(right, sizeof right, "%s - snooze %ld min", kToneNames[(int)a.tone], (long)a.snooze);
        lv_obj_t *tn = label(row, right, Font::Body, true);
        lv_obj_align(tn, LV_ALIGN_RIGHT_MID, -8, 0);
        g_focus->add(row, kAlarm, (int)i);
    }
}

static const AlarmRow *focused()
{
    const hb::focus::Item *it = g_focus->focused();
    if (it == nullptr || it->kind != kAlarm || it->index >= (int)g.alarms->size()) return nullptr;
    return &(*g.alarms)[(size_t)it->index];
}

void toggleFocusedAlarm()
{
    const AlarmRow *a = focused();
    if (a == nullptr) return;
    AlarmRow on = *a;
    on.enabled = true;
    if (!a->enabled && a->days == 0 && nextRing(on, g.now) == 0) {
        // A once-alarm whose day has passed: switched on for its next time.
        AlarmDraft d;
        d.time = a->time;
        d.days = 0;
        d.date = nextOnceDate(a->time, g.today, (WallMinutes)((g.now + tzOffset(g.home, g.now)) % 86400 / 60));
        d.tone = a->tone;
        d.snooze = a->snooze;
        d.enabled = true;
        copyUtf8(d.label, sizeof d.label, a->label);
        if (!scheduleEditAlarm(a->id, d)) hb::shell::toast("Not changed - alarms.json is read-only");
        return;
    }
    if (!scheduleEnableAlarm(a->id, !a->enabled)) hb::shell::toast("Not changed - alarms.json is read-only");
}

static void deleteNow(void *)
{
    hb::dialog::close(false);
    if (!scheduleRemove(s_id)) hb::shell::toast("Not deleted - alarms.json is read-only");
}

static void askDelete(const char *label)
{
    lv_obj_t *body = hb::dialog::open("Delete?", 640);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", label[0] ? label : "Alarm");
    hb::dialog::addAction(body, "", "Delete", deleteNow, nullptr);
}

void deleteFocusedAlarm()
{
    const AlarmRow *a = focused();
    if (a == nullptr) {
        hb::shell::toast("Select an alarm first");
        return;
    }
    snprintf(s_id, sizeof s_id, "%s", a->id);
    askDelete(a->label);
}

bool alarmsKey(uint32_t code)
{
    switch (code) {
        case kKeyEnter: g_focus->activateCurrent(); return true;
        case ' ': toggleFocusedAlarm(); return true;
        case kKeyDel:
        case kKeyBackspace: deleteFocusedAlarm(); return true;
        case kKeyDown: g_focus->step(1); return true;
        case kKeyUp: g_focus->step(-1); return true;
        default: return false;
    }
}

// ---- the dialog -------------------------------------------------------------------------------

static void openDialog();

static WallMinutes nowMinutes() { return (WallMinutes)((g.now + tzOffset(g.home, g.now)) % 86400 / 60); }

static void dialogDone(bool ok)
{
    if (!ok) return;
    AlarmDraft &d = *s_draft;
    if (s_repeat == 4 && d.days == 0) {
        hb::shell::toast("Pick at least one day");
        lv_async_call([](void *) { openDialog(); }, nullptr);
        return;
    }
    if (s_repeat < 4) d.days = kPresetDays[s_repeat];
    if (d.days == 0 && !s_dateTouched) d.date = nextOnceDate(d.time, g.today, nowMinutes());
    if (d.days == 0) {
        // Once: a time already past on the chosen day moves to its next time.
        const int64_t t = localToUtc(d.date.year, d.date.month, d.date.day, d.time / 60, d.time % 60, 0, g.home);
        if (!d.date.valid() || t <= g.now) d.date = nextOnceDate(d.time, g.today, nowMinutes());
    }
    const bool saved = s_new ? scheduleNewAlarm(d, nullptr, 0) : scheduleEditAlarm(s_id, d);
    if (!saved) hb::shell::toast("Not saved - alarms.json is read-only or the alarm is gone");
}

static void openDialog()
{
    AlarmDraft &d = *s_draft;
    lv_obj_t *body = hb::dialog::open(s_new ? "New alarm" : "Edit alarm", 860, dialogDone);
    lv_obj_t *first = hb::dialog::addTime(body, "Time", &d.time);
    hb::dialog::addText(body, "Label", d.label, sizeof d.label, false);
    lv_obj_t *rep = lv_obj_get_parent(hb::dialog::addChoice(body, "Repeat", kRepeatNames, 5, s_repeat, [](int32_t i) {
        const int was = s_repeat;
        s_repeat = i;
        if (i < 4) s_draft->days = kPresetDays[i];
        if ((was == 0) != (i == 0) || (was == 4) != (i == 4)) {  // rows change: Date or the day toggles
            s_focusRepeat = true;
            lv_async_call([](void *) { openDialog(); }, nullptr);
        }
    }));
    if (s_repeat == 0) hb::dialog::addDate(body, "Date", &d.date, [] { s_dateTouched = true; });
    if (s_repeat == 4) hb::dialog::addWeekdays(body, "Days", &d.days);
    hb::dialog::addChoice(body, "Tone", kToneNames, kTones, (int)d.tone, [](int32_t i) {
        s_draft->tone = (Tone)i;
        if (g_previewTone != nullptr) g_previewTone(i);  // a sample, played off the UI task
    });
    static const char *const kSnooze[] = {"5 min", "10 min", "15 min"};
    static const int32_t kSnoozeMin[] = {5, 10, 15};
    int sel = 0;
    for (int i = 0; i < 3; ++i)
        if (kSnoozeMin[i] == d.snooze) sel = i;
    hb::dialog::addChoice(body, "Snooze", kSnooze, 3, sel, [](int32_t i) { s_draft->snooze = kSnoozeMin[i]; });
    static const char *const kOnOff[] = {"Off", "On"};
    hb::dialog::addChoice(body, "On", kOnOff, 2, d.enabled ? 1 : 0, [](int32_t i) { s_draft->enabled = i == 1; });
    if (!s_new) {
        hb::dialog::addButton("[Ctrl+X] Delete", [](void *) { askDelete(s_draft->label); }, nullptr);
        hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
            if (m != kCtrl || c != 'x') return false;
            lv_async_call([](void *) { askDelete(s_draft->label); }, nullptr);
            return true;
        });
    }
    hb::dialog::focus(s_focusRepeat ? rep : first);
    s_focusRepeat = false;
}

static void ensureDraft()
{
    if (s_draft != nullptr) return;
    void *mem = cJSON_malloc(sizeof(AlarmDraft));
    s_draft = mem ? new (mem) AlarmDraft() : nullptr;
}

static int repeatIndex(uint8_t days)
{
    for (int i = 0; i < 4; ++i)
        if (kPresetDays[i] == days) return i;
    return 4;
}

void newAlarm()
{
    ensureDraft();
    *s_draft = AlarmDraft{};
    s_draft->time = 7 * 60;
    s_draft->date = nextOnceDate(s_draft->time, g.today, nowMinutes());
    s_new = true;
    s_repeat = 0;
    s_dateTouched = false;
    openDialog();
}

void editAlarm(const AlarmRow &a)
{
    ensureDraft();
    *s_draft = AlarmDraft{};
    copyUtf8(s_draft->label, sizeof s_draft->label, a.label);
    s_draft->time = a.time;
    s_draft->days = a.days;
    s_draft->date = a.date.valid() ? a.date : nextOnceDate(a.time, g.today, nowMinutes());
    s_draft->tone = a.tone;
    s_draft->snooze = a.snooze;
    s_draft->enabled = a.enabled;
    snprintf(s_id, sizeof s_id, "%s", a.id);
    s_new = false;
    s_repeat = repeatIndex(a.days);
    s_dateTouched = a.days == 0;  // an existing once-alarm keeps its day
    openDialog();
}

}  // namespace hb::app::time
