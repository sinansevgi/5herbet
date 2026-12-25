#include "hb_focus.h"

#include "hb_theme.h"

namespace hb::focus {

static void markTree(lv_obj_t *o, bool on)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
        if (on) lv_obj_add_state(c, LV_STATE_USER_2);
        else lv_obj_remove_state(c, LV_STATE_USER_2);
        markTree(c, on);
    }
}

void List::clear()
{
    items_.clear();
    cur_ = -1;
}

// The list's address and the stop's index travel in the event: a list
// outlives its view, and every rebuild clears it first.
struct Hit {
    List *list;
    int index;
};

void List::clicked(lv_event_t *e)
{
    auto *h = static_cast<Hit *>(lv_event_get_user_data(e));
    if (h->index >= (int)h->list->size()) return;
    h->list->focus(h->index);
    h->list->activateCurrent();
}

int List::add(lv_obj_t *obj, uint8_t kind, int index, int32_t data)
{
    const int i = (int)items_.size();
    items_.push_back(Item{obj, kind, (int16_t)index, data});
    lv_obj_add_style(obj, hb::theme::selected(), LV_STATE_CHECKED);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    auto *h = static_cast<Hit *>(lv_malloc(sizeof(Hit)));
    *h = {this, i};
    lv_obj_add_event_cb(obj, clicked, LV_EVENT_CLICKED, h);
    lv_obj_add_event_cb(obj, [](lv_event_t *ev) { lv_free(lv_event_get_user_data(ev)); }, LV_EVENT_DELETE, h);
    return i;
}

void List::focus(int i)
{
    if (items_.empty()) return;
    if (i < 0) i = 0;
    if (i >= (int)items_.size()) i = (int)items_.size() - 1;
    if (cur_ >= 0 && cur_ < (int)items_.size()) {
        lv_obj_remove_state(items_[(size_t)cur_].obj, LV_STATE_CHECKED);
        markTree(items_[(size_t)cur_].obj, false);
    }
    cur_ = i;
    lv_obj_t *o = items_[(size_t)i].obj;
    lv_obj_add_state(o, LV_STATE_CHECKED);
    markTree(o, true);
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    if (moved_ != nullptr) moved_(items_[(size_t)i]);
}

void List::blur()
{
    if (cur_ >= 0 && cur_ < (int)items_.size()) {
        lv_obj_remove_state(items_[(size_t)cur_].obj, LV_STATE_CHECKED);
        markTree(items_[(size_t)cur_].obj, false);
    }
    cur_ = -1;
}

const Item *List::focused() const
{
    return cur_ >= 0 && cur_ < (int)items_.size() ? &items_[(size_t)cur_] : nullptr;
}

bool List::step(int dir, uint32_t kinds)
{
    for (int i = cur_ + dir; i >= 0 && i < (int)items_.size(); i += dir) {
        if (kinds & bit(items_[(size_t)i].kind)) {
            focus(i);
            return true;
        }
    }
    return false;
}

int List::find(uint8_t kind, int index, int32_t data) const
{
    for (size_t i = 0; i < items_.size(); ++i) {
        const Item &it = items_[i];
        if (it.kind == kind && (index == -1 || it.index == index) && (data == INT32_MIN || it.data == data))
            return (int)i;
    }
    return -1;
}

void List::activateCurrent()
{
    if (const Item *it = focused(); it != nullptr && activate_ != nullptr) activate_(*it);
}

}  // namespace hb::focus
