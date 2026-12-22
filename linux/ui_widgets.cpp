// Berry Burst Radio for Linux — widget helpers, the list view, the page base and shared list text.
#include <algorithm>

#include "ui.h"

namespace wdl {

namespace {

// A handler kept on its widget, with a "silent" count: while it is above zero, changes made by the program are
// not passed on as if the user had made them.
template <typename F>
struct Handler {
  F fn;
  int silent = 0;
};

template <typename F>
Handler<F>* attach(GtkWidget* w, F fn) {
  auto* h = new Handler<F>{std::move(fn), 0};
  g_object_set_data_full(G_OBJECT(w), "wd-handler", h, [](gpointer p) { delete static_cast<Handler<F>*>(p); });
  return h;
}

template <typename F>
Handler<F>* handlerOf(GtkWidget* w) {
  return static_cast<Handler<F>*>(g_object_get_data(G_OBJECT(w), "wd-handler"));
}

// "_Country:" -> "Country" (the spoken name has no mnemonic mark and no colon)
std::string plainName(const std::string& text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '_') {
      if (i + 1 < text.size() && text[i + 1] == '_') {
        out += '_';
        ++i;
      }
      continue;
    }
    out += text[i];
  }
  while (!out.empty() && (out.back() == ':' || out.back() == ' ')) out.pop_back();
  return out;
}

}  // namespace

void setAccName(GtkWidget* w, const std::string& name) {
  if (!w) return;
  AtkObject* a = gtk_widget_get_accessible(w);
  if (a) atk_object_set_name(a, name.c_str());
}

void setAccDescription(GtkWidget* w, const std::string& text) {
  if (!w) return;
  AtkObject* a = gtk_widget_get_accessible(w);
  if (a) atk_object_set_description(a, text.c_str());
}

GtkWidget* makeLabel(const std::string& text, const char* cssClass, bool wrap) {
  GtkWidget* l = gtk_label_new(text.c_str());
  gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
  if (wrap) {
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 90);
  }
  if (cssClass) gtk_style_context_add_class(gtk_widget_get_style_context(l), cssClass);
  gtk_widget_show(l);
  return l;
}

void setLabelText(GtkWidget* label, const std::string& text) {
  if (!label) return;
  const char* cur = gtk_label_get_text(GTK_LABEL(label));
  if (cur && text == cur) return;
  gtk_label_set_text(GTK_LABEL(label), text.c_str());
}

GtkWidget* makeHeading(const std::string& text, const char* cssClass, int level) {
  GtkWidget* l = makeLabel(text, cssClass, true);
  AtkObject* a = gtk_widget_get_accessible(l);
  if (a) atk_object_set_role(a, ATK_ROLE_HEADING);
  g_object_set_data(G_OBJECT(l), "wd-heading-level", GINT_TO_POINTER(level));
  return l;
}

GtkWidget* makeButton(const std::string& title, std::function<void()> onClick) {
  GtkWidget* b = gtk_button_new_with_label(title.c_str());
  gtk_widget_set_can_focus(b, TRUE);
  gtk_widget_set_halign(b, GTK_ALIGN_START);
  attach(b, std::move(onClick));
  g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer) {
                     auto* h = handlerOf<std::function<void()>>(GTK_WIDGET(btn));
                     if (h && h->fn && !h->silent) h->fn();
                   }),
                   nullptr);
  gtk_widget_show(b);
  return b;
}

void setButtonTitle(GtkWidget* button, const std::string& title) {
  if (!button) return;
  const char* cur = gtk_button_get_label(GTK_BUTTON(button));
  if (cur && title == cur) return;
  gtk_button_set_label(GTK_BUTTON(button), title.c_str());
}

GtkWidget* makeCheck(const std::string& title, bool on, std::function<void(bool)> onToggle) {
  GtkWidget* c = gtk_check_button_new_with_label(title.c_str());
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c), on);
  gtk_widget_set_halign(c, GTK_ALIGN_START);
  attach(c, std::move(onToggle));
  g_signal_connect(c, "toggled", G_CALLBACK(+[](GtkToggleButton* t, gpointer) {
                     auto* h = handlerOf<std::function<void(bool)>>(GTK_WIDGET(t));
                     if (h && h->fn && !h->silent) h->fn(gtk_toggle_button_get_active(t) != FALSE);
                   }),
                   nullptr);
  gtk_widget_show(c);
  return c;
}

void setCheckSilently(GtkWidget* check, bool on) {
  if (!check) return;
  if ((gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check)) != FALSE) == on) return;
  auto* h = handlerOf<std::function<void(bool)>>(check);
  if (h) ++h->silent;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(check), on);
  if (h) --h->silent;
}

GtkWidget* makeCombo(const std::string& accName, std::function<void(int)> onChange) {
  // Not set_can_focus on the combo itself: its button takes the focus, and a focusable combo box hands the focus
  // back to that button on every Tab, so Tab could never leave it.
  GtkWidget* c = gtk_combo_box_text_new();
  gtk_widget_set_halign(c, GTK_ALIGN_START);
  // No ATK name of our own: a GTK 3 combo box is named by its current choice, which screen readers (Linda, Orca)
  // read as its value, and its label comes from the labelled-by relation (labelled() or a mnemonic label).
  (void)accName;
  attach(c, std::move(onChange));
  g_signal_connect(c, "changed", G_CALLBACK(+[](GtkComboBox* cb, gpointer) {
                     auto* h = handlerOf<std::function<void(int)>>(GTK_WIDGET(cb));
                     int i = gtk_combo_box_get_active(cb);
                     if (h && h->fn && !h->silent && i >= 0) h->fn(i);
                   }),
                   nullptr);
  gtk_widget_show(c);
  return c;
}

void fillComboSilently(GtkWidget* combo, const std::vector<std::string>& items, int sel) {
  if (!combo) return;
  auto* h = handlerOf<std::function<void(int)>>(combo);
  if (h) ++h->silent;
  gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
  for (auto& s : items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), s.c_str());
  if (sel >= 0 && sel < (int)items.size()) gtk_combo_box_set_active(GTK_COMBO_BOX(combo), sel);
  if (h) --h->silent;
}

void setComboSilently(GtkWidget* combo, int index) {
  if (!combo || gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) == index) return;
  auto* h = handlerOf<std::function<void(int)>>(combo);
  if (h) ++h->silent;
  gtk_combo_box_set_active(GTK_COMBO_BOX(combo), index);
  if (h) --h->silent;
}

int comboIndex(GtkWidget* combo) { return combo ? gtk_combo_box_get_active(GTK_COMBO_BOX(combo)) : -1; }

GtkWidget* makeSlider(const std::string& accName, double lo, double hi, double step,
                      std::function<void(double)> onChange) {
  GtkWidget* s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, step);
  gtk_scale_set_draw_value(GTK_SCALE(s), TRUE);
  gtk_scale_set_value_pos(GTK_SCALE(s), GTK_POS_RIGHT);
  gtk_scale_set_digits(GTK_SCALE(s), 0);
  gtk_range_set_increments(GTK_RANGE(s), step, step * 10);
  gtk_widget_set_can_focus(s, TRUE);
  gtk_widget_set_size_request(s, 260, -1);
  gtk_widget_set_halign(s, GTK_ALIGN_START);
  setAccName(s, accName);
  attach(s, std::move(onChange));
  g_signal_connect(s, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer) {
                     auto* h = handlerOf<std::function<void(double)>>(GTK_WIDGET(r));
                     if (h && h->fn && !h->silent) h->fn(gtk_range_get_value(r));
                   }),
                   nullptr);
  gtk_widget_show(s);
  return s;
}

void setSliderSilently(GtkWidget* slider, double value) {
  if (!slider || gtk_range_get_value(GTK_RANGE(slider)) == value) return;
  auto* h = handlerOf<std::function<void(double)>>(slider);
  if (h) ++h->silent;
  gtk_range_set_value(GTK_RANGE(slider), value);
  if (h) --h->silent;
}

double sliderValue(GtkWidget* slider) { return slider ? gtk_range_get_value(GTK_RANGE(slider)) : 0.0; }

GtkWidget* makeEntry(const std::string& accName, const std::string& placeholder) {
  GtkWidget* e = gtk_entry_new();
  if (!placeholder.empty()) gtk_entry_set_placeholder_text(GTK_ENTRY(e), placeholder.c_str());
  gtk_entry_set_width_chars(GTK_ENTRY(e), 36);
  setAccName(e, accName);
  gtk_widget_show(e);
  return e;
}

std::string entryText(GtkWidget* entry) {
  const char* t = entry ? gtk_entry_get_text(GTK_ENTRY(entry)) : nullptr;
  return t ? t : "";
}

GtkWidget* labelled(const std::string& labelText, GtkWidget* control, bool sideBySide) {
  GtkWidget* box = sideBySide ? hbox(12) : vbox(6);
  GtkWidget* l = gtk_label_new_with_mnemonic(labelText.c_str());
  gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
  gtk_label_set_mnemonic_widget(GTK_LABEL(l), control);
  gtk_widget_show(l);
  gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), control, !sideBySide, !sideBySide, 0);
  if (!GTK_IS_COMBO_BOX(control)) setAccName(control, plainName(labelText));
  // Lists get their name from the list itself (the scroller holds the tree view).
  if (GTK_IS_SCROLLED_WINDOW(control)) {
    GtkWidget* child = gtk_bin_get_child(GTK_BIN(control));
    if (child) {
      gtk_label_set_mnemonic_widget(GTK_LABEL(l), child);
      setAccName(child, plainName(labelText));
    }
  }
  return box;
}

GtkWidget* hbox(int spacing) {
  GtkWidget* b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
  gtk_widget_show(b);
  return b;
}

GtkWidget* vbox(int spacing) {
  GtkWidget* b = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
  gtk_widget_show(b);
  return b;
}

GtkWidget* makeReadOnlyText(const std::string& accName, const std::string& text, int minHeight) {
  GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sc), GTK_SHADOW_IN);
  gtk_widget_set_can_focus(sc, FALSE);
  gtk_widget_set_size_request(sc, -1, minHeight);
  GtkWidget* tv = gtk_text_view_new();
  gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), TRUE);  // the caret lets screen readers read line by line
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 6);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), text.c_str(), -1);
  setAccName(tv, accName);
  gtk_container_add(GTK_CONTAINER(sc), tv);
  gtk_widget_show_all(sc);
  return sc;
}

void showWidget(GtkWidget* w, bool on) {
  if (!w || (gtk_widget_get_visible(w) != FALSE) == on) return;
  if (!on) {
    GtkWidget* top = gtk_widget_get_toplevel(w);
    GtkWidget* f = GTK_IS_WINDOW(top) ? gtk_window_get_focus(GTK_WINDOW(top)) : nullptr;
    if (f && (f == w || gtk_widget_is_ancestor(f, w))) gtk_widget_child_focus(top, GTK_DIR_TAB_FORWARD);
  }
  if (on)
    gtk_widget_show(w);
  else
    gtk_widget_hide(w);
}

// ---------------------------------------------------------------------------------------------------------
// ListView

ListView::ListView(const std::string& accName, const std::vector<std::string>& columns, bool headers) {
  columns_ = std::max<int>(1, (int)columns.size());
  std::vector<GType> types((size_t)columns_, G_TYPE_STRING);
  store_ = gtk_list_store_newv(columns_, types.data());
  view_ = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store_));
  gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(view_), headers);
  gtk_tree_view_set_enable_search(GTK_TREE_VIEW(view_), TRUE);
  gtk_tree_view_set_search_column(GTK_TREE_VIEW(view_), 0);
  gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(view_), FALSE);
  for (int i = 0; i < columns_; ++i) {
    GtkCellRenderer* r = gtk_cell_renderer_text_new();
    g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, "ypad", 4, nullptr);
    const char* title = i < (int)columns.size() ? columns[(size_t)i].c_str() : "";
    GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(title, r, "text", i, nullptr);
    gtk_tree_view_column_set_resizable(c, TRUE);
    gtk_tree_view_column_set_expand(c, TRUE);
    gtk_tree_view_column_set_min_width(c, i == 0 ? 180 : 90);
    gtk_tree_view_append_column(GTK_TREE_VIEW(view_), c);
  }
  GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view_));
  gtk_tree_selection_set_mode(sel, GTK_SELECTION_BROWSE);
  g_signal_connect(sel, "changed", G_CALLBACK(&ListView::selChanged), this);
  g_signal_connect(view_, "row-activated", G_CALLBACK(&ListView::rowActivated), this);
  g_signal_connect(view_, "key-press-event", G_CALLBACK(&ListView::keyPress), this);
  g_signal_connect(view_, "button-press-event", G_CALLBACK(&ListView::buttonPress), this);
  g_signal_connect(view_, "popup-menu", G_CALLBACK(&ListView::popupMenu), this);
  gtk_widget_set_can_focus(view_, TRUE);
  setAccName(view_, accName);
  scroller_ = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller_), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(scroller_), GTK_SHADOW_IN);
  gtk_widget_set_can_focus(scroller_, FALSE);
  gtk_container_add(GTK_CONTAINER(scroller_), view_);
  gtk_widget_show_all(scroller_);
  g_object_ref_sink(scroller_);  // kept alive with this object, whoever packs it
}

ListView::~ListView() {
  if (view_) {
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view_));
    g_signal_handlers_disconnect_by_data(sel, this);
    g_signal_handlers_disconnect_by_data(view_, this);
  }
  if (scroller_) g_object_unref(scroller_);
  if (store_) g_object_unref(store_);
}

void ListView::setMinHeight(int px) { gtk_widget_set_size_request(scroller_, -1, px); }

void ListView::setRows(const std::vector<std::vector<std::string>>& rows, int select) {
  ++silent_;
  gtk_list_store_clear(store_);
  --silent_;
  appendRows(rows);
  if (select >= 0) this->select(select, true);
}

void ListView::appendRows(const std::vector<std::vector<std::string>>& rows) {
  ++silent_;
  // A model change re-selects the first row in browse mode: keep the selection where it was.
  int keep = selected();
  for (auto& cells : rows) {
    GtkTreeIter it;
    gtk_list_store_append(store_, &it);
    for (int c = 0; c < columns_ && c < (int)cells.size(); ++c)
      gtk_list_store_set(store_, &it, c, cells[(size_t)c].c_str(), -1);
  }
  if (keep >= 0) select(keep, false);
  --silent_;
}

void ListView::setRow(int index, const std::vector<std::string>& cells) {
  GtkTreeIter it;
  if (index < 0 || !gtk_tree_model_iter_nth_child(GTK_TREE_MODEL(store_), &it, nullptr, index)) return;
  ++silent_;
  for (int c = 0; c < columns_ && c < (int)cells.size(); ++c) {
    gchar* cur = nullptr;
    gtk_tree_model_get(GTK_TREE_MODEL(store_), &it, c, &cur, -1);
    bool same = cur && cells[(size_t)c] == cur;
    g_free(cur);
    if (!same) gtk_list_store_set(store_, &it, c, cells[(size_t)c].c_str(), -1);
  }
  --silent_;
}

int ListView::count() const { return gtk_tree_model_iter_n_children(GTK_TREE_MODEL(store_), nullptr); }

int ListView::selected() const {
  GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(view_));
  GtkTreeModel* m = nullptr;
  GtkTreeIter it;
  if (!gtk_tree_selection_get_selected(sel, &m, &it)) return -1;
  GtkTreePath* p = gtk_tree_model_get_path(m, &it);
  int i = p ? gtk_tree_path_get_indices(p)[0] : -1;
  if (p) gtk_tree_path_free(p);
  return i;
}

void ListView::select(int index, bool scroll) {
  if (index < 0 || index >= count()) return;
  ++silent_;
  GtkTreePath* p = gtk_tree_path_new_from_indices(index, -1);
  // The cursor (the focused row screen readers follow) and the selection move together.
  gtk_tree_view_set_cursor(GTK_TREE_VIEW(view_), p, nullptr, FALSE);
  if (scroll && gtk_widget_get_realized(view_)) gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(view_), p, nullptr, FALSE, 0, 0);
  gtk_tree_path_free(p);
  --silent_;
}

void ListView::selChanged(GtkTreeSelection*, gpointer self) {
  auto* l = static_cast<ListView*>(self);
  if (l->silent_ > 0 || !l->onSelect) return;
  int i = l->selected();
  if (i >= 0) l->onSelect(i);
}

void ListView::rowActivated(GtkTreeView*, GtkTreePath* path, GtkTreeViewColumn*, gpointer self) {
  auto* l = static_cast<ListView*>(self);
  if (l->onActivate && path) l->onActivate(gtk_tree_path_get_indices(path)[0]);
}

gboolean ListView::keyPress(GtkWidget*, GdkEventKey* ev, gpointer self) {
  auto* l = static_cast<ListView*>(self);
  GdkModifierType mods = (GdkModifierType)(ev->state & gtk_accelerator_get_default_mod_mask());
  if (l->onKey && l->onKey(ev->keyval, mods)) return TRUE;
  return FALSE;
}

gboolean ListView::buttonPress(GtkWidget* w, GdkEventButton* ev, gpointer self) {
  auto* l = static_cast<ListView*>(self);
  if (ev->type != GDK_BUTTON_PRESS || ev->button != 3 || !l->onContextMenu) return FALSE;
  GtkTreePath* p = nullptr;
  if (!gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), (int)ev->x, (int)ev->y, &p, nullptr, nullptr, nullptr)) return FALSE;
  int i = gtk_tree_path_get_indices(p)[0];
  gtk_tree_path_free(p);
  l->select(i, false);
  if (l->onSelect) l->onSelect(i);
  l->onContextMenu(i, (GdkEvent*)ev);
  return TRUE;
}

gboolean ListView::popupMenu(GtkWidget*, gpointer self) {
  auto* l = static_cast<ListView*>(self);
  int i = l->selected();
  if (!l->onContextMenu || i < 0) return FALSE;
  l->onContextMenu(i, nullptr);
  return TRUE;
}

// ---------------------------------------------------------------------------------------------------------
// Page

GtkWidget* Page::widget() {
  if (root_) return root_;
  box_ = vbox(12);
  gtk_widget_set_margin_start(box_, 24);
  gtk_widget_set_margin_end(box_, 24);
  gtk_widget_set_margin_top(box_, 20);
  gtk_widget_set_margin_bottom(box_, 24);
  if (scrolls()) {
    GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_can_focus(sc, FALSE);
    gtk_container_add(GTK_CONTAINER(sc), box_);  // adds a viewport
    // Tab into a control below the fold scrolls it into view.
    gtk_container_set_focus_vadjustment(GTK_CONTAINER(box_),
                                        gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)));
    gtk_widget_show(sc);
    root_ = sc;
  } else {
    root_ = box_;
  }
  g_object_ref_sink(root_);
  build();
  return root_;
}

GtkWidget* Page::addTitle(const std::string& title, const std::string& subtitle) {
  add(makeHeading(title, "wd-title", 1));
  GtkWidget* sub = makeLabel(subtitle, "dim-label");
  add(sub);
  return sub;
}

void Page::add(GtkWidget* w, bool expand) { gtk_box_pack_start(GTK_BOX(box_), w, expand, expand, 0); }

// ---------------------------------------------------------------------------------------------------------
// Shared list text

std::vector<std::string> stationCells(App& app, const wd::Station& s, const std::string* note) {
  std::vector<std::string> c;
  c.push_back(app.core.library().displayName(s));
  c.push_back(s.location());
  c.push_back(s.genre());
  if (note) {
    c.push_back(*note);
  } else {
    std::string q = s.quality();
    std::string hd = s.hdChannel();
    if (!hd.empty() && q.find(hd) == std::string::npos) q = q.empty() ? hd : hd + ", " + q;
    c.push_back(q);
  }
  return c;
}

std::string facetText(const wd::Facet& f) { return f.display.empty() ? f.name : f.display; }

}  // namespace wdl
