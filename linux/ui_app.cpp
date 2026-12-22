// Berry Burst Radio for Linux — main window: sidebar, page host, player bar, menus and their keys, F6,
// announcements (ATK notification -> AT-SPI object:announcement, read by Linda and Orca; optionally Speech
// Dispatcher), the station logo and the station actions.
#include <speech-dispatcher/libspeechd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "catalog.h"
#include "platform.h"
#include "ui.h"

namespace wdl {

App* g_app = nullptr;

namespace {

const char* kCss =
    ".wd-title { font-size: 150%; font-weight: 600; }\n"
    ".wd-station { font-size: 190%; font-weight: 600; }\n"
    ".wd-section { font-size: 115%; font-weight: 600; }\n"
    ".wd-bold { font-weight: 600; }\n"
    ".wd-sidebar { font-size: 105%; }\n"
    ".wd-sidebar row, .wd-sidebar .cell { padding-top: 6px; padding-bottom: 6px; }\n";

guint keyForPage(const std::string& k) {
  if (k.size() != 1) return 0;
  char c = k[0];
  if (c >= '0' && c <= '9') return GDK_KEY_0 + (guint)(c - '0');
  if (c >= 'A' && c <= 'Z') return GDK_KEY_a + (guint)(c - 'A');
  if (c >= 'a' && c <= 'z') return GDK_KEY_a + (guint)(c - 'a');
  if (c == ',') return GDK_KEY_comma;
  if (c == '.') return GDK_KEY_period;
  return 0;
}

}  // namespace

App::App() { g_app = this; }

App::~App() {
  core.shutdown();
  if (speech_) spd_close(static_cast<SPDConnection*>(speech_));
  if (logo) g_object_unref(logo);
  g_app = nullptr;
}

// Any thread: queue fn to run on the UI thread.
void App::post(std::function<void()> fn) {
  bool first = false;
  {
    std::lock_guard<std::mutex> lk(qm_);
    first = queue_.empty();
    queue_.push_back(std::move(fn));
  }
  if (first) g_idle_add_full(G_PRIORITY_DEFAULT, &App::runQueuedCb, this, nullptr);
}

gboolean App::runQueuedCb(gpointer self) {
  auto* a = static_cast<App*>(self);
  std::deque<std::function<void()>> q;
  {
    std::lock_guard<std::mutex> lk(a->qm_);
    q.swap(a->queue_);
  }
  if (a->closing_) return G_SOURCE_REMOVE;
  for (auto& f : q)
    if (f) f();
  return G_SOURCE_REMOVE;
}

// ---------------------------------------------------------------------------------------------------------

int App::run(int argc, char** argv) {
  gtk_init(&argc, &argv);
  g_set_application_name(wd::kAppName);
  gtk_window_set_default_icon_name("berry-burst-radio");

  GtkCssProvider* css = gtk_css_provider_new();
  gtk_css_provider_load_from_data(css, kCss, -1, nullptr);
  gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(css);

  std::string err;
  core.start([this](std::function<void()> f) { post(std::move(f)); }, err);
  buildWindow();
  restoreWindowFrame();
  gtk_widget_show(window);
  showPageById("now", false);
  Page* p = currentPage();
  GtkWidget* f = p ? p->firstFocus() : nullptr;
  if (f && gtk_widget_get_visible(f) && gtk_widget_is_sensitive(f))
    gtk_widget_grab_focus(f);
  else
    gtk_widget_grab_focus(sidebar_);
  libVersion_ = core.library().version();
  tickTimer_ = g_timeout_add(250, &App::tickCb, this);
  if (!err.empty()) {
    wd::logf("Linux: %s", err.c_str());
    std::string msg = err + ".\n\nCheck that speakers or headphones are connected and chosen in the sound "
                            "settings, then open " + wd::kAppName + " again.";
    post([this, msg] {
      GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
                                            GTK_BUTTONS_OK, "%s", msg.c_str());
      gtk_window_set_title(GTK_WINDOW(d), wd::kAppName);
      gtk_dialog_run(GTK_DIALOG(d));
      gtk_widget_destroy(d);
    });
  }
  gtk_main();
  return 0;
}

void App::buildWindow() {
  window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(window), wd::kAppName);
  gtk_window_set_default_size(GTK_WINDOW(window), 1120, 760);
  gtk_widget_set_size_request(window, 760, 520);
  g_signal_connect(window, "delete-event", G_CALLBACK(&App::deleteCb), this);
  g_signal_connect(window, "key-press-event", G_CALLBACK(&App::keyPressCb), this);
  if (getenv("BBR_DEBUG_FOCUS")) {  // tests: log every focus change and key
    g_signal_connect(window, "set-focus", G_CALLBACK(+[](GtkWindow*, GtkWidget* w, gpointer) {
                       AtkObject* a = w ? gtk_widget_get_accessible(w) : nullptr;
                       wd::logf("focus: %s '%s'", w ? G_OBJECT_TYPE_NAME(w) : "(none)",
                                a && atk_object_get_name(a) ? atk_object_get_name(a) : "");
                     }),
                     nullptr);
    g_signal_connect(window, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* ev, gpointer) -> gboolean {
                       GtkWidget* f = gtk_window_get_focus(GTK_WINDOW(g_app->window));
                       std::string chain;
                       for (GtkWidget* w = f; w; w = gtk_widget_get_parent(w))
                         chain += std::string(G_OBJECT_TYPE_NAME(w)) + (gtk_widget_get_mapped(w) ? "" : "(unmapped)") +
                                  (gtk_widget_is_sensitive(w) ? "" : "(insensitive)") + " < ";
                       GtkWidget* grab = gtk_grab_get_current();
                       wd::logf("key: %s state 0x%x focus-chain: %s grab: %s", gdk_keyval_name(ev->keyval), (unsigned)ev->state, chain.c_str(),
                                grab ? G_OBJECT_TYPE_NAME(grab) : "none");
                       return FALSE;
                     }),
                     nullptr);
  }

  GtkAccelGroup* accel = gtk_accel_group_new();
  gtk_window_add_accel_group(GTK_WINDOW(window), accel);

  GtkWidget* outer = vbox(0);
  gtk_container_add(GTK_CONTAINER(window), outer);
  GtkWidget* menubar = gtk_menu_bar_new();
  gtk_box_pack_start(GTK_BOX(outer), menubar, FALSE, FALSE, 0);

  GtkWidget* main = hbox(0);
  gtk_box_pack_start(GTK_BOX(outer), main, TRUE, TRUE, 0);

  // pages
  for (auto& pi : wd::pages()) {
    std::string id = pi.id;
    std::unique_ptr<Page> page;
    if (id == "now") page = makeNowPlayingPage(*this);
    else if (id == "sound") page = makeSoundPage(*this);
    else if (id == "settings") page = makeSettingsPage(*this);
    else page = makeStationListPage(*this, id);
    pages_.push_back(std::move(page));
  }

  buildSidebar();
  GtkWidget* sideScroll = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sideScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sideScroll, 236, -1);
  gtk_widget_set_can_focus(sideScroll, FALSE);
  gtk_container_add(GTK_CONTAINER(sideScroll), sidebar_);
  gtk_widget_show_all(sideScroll);
  gtk_box_pack_start(GTK_BOX(main), sideScroll, FALSE, FALSE, 0);
  GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
  gtk_widget_show(sep);
  gtk_box_pack_start(GTK_BOX(main), sep, FALSE, FALSE, 0);

  GtkWidget* right = vbox(0);
  gtk_box_pack_start(GTK_BOX(main), right, TRUE, TRUE, 0);
  host_ = vbox(0);
  gtk_box_pack_start(GTK_BOX(right), host_, TRUE, TRUE, 0);
  barHost_ = vbox(0);
  GtkWidget* barSep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_show(barSep);
  gtk_box_pack_start(GTK_BOX(barHost_), barSep, FALSE, FALSE, 0);
  bar_ = makePlayerBar(*this);
  gtk_box_pack_start(GTK_BOX(barHost_), bar_->widget(), FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(right), barHost_, FALSE, FALSE, 0);

  buildMenus(menubar, accel);
  gtk_widget_show_all(menubar);
}

void App::buildSidebar() {
  sideStore_ = gtk_tree_store_new(3, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT);  // title, page index (-1 group), weight
  const auto& ps = wd::pages();
  std::vector<std::string> groups;
  for (auto& p : ps)
    if (std::find(groups.begin(), groups.end(), std::string(p.group)) == groups.end()) groups.push_back(p.group);
  sidePaths_.assign(ps.size(), std::string());
  for (auto& g : groups) {
    GtkTreeIter gi;
    gtk_tree_store_append(sideStore_, &gi, nullptr);
    gtk_tree_store_set(sideStore_, &gi, 0, g.c_str(), 1, -1, 2, (int)PANGO_WEIGHT_BOLD, -1);
    for (size_t i = 0; i < ps.size(); ++i) {
      if (g != ps[i].group) continue;
      GtkTreeIter ci;
      gtk_tree_store_append(sideStore_, &ci, &gi);
      gtk_tree_store_set(sideStore_, &ci, 0, ps[i].title, 1, (int)i, 2, (int)PANGO_WEIGHT_NORMAL, -1);
      gchar* path = gtk_tree_model_get_string_from_iter(GTK_TREE_MODEL(sideStore_), &ci);
      sidePaths_[i] = path ? path : "";
      g_free(path);
    }
  }
  sidebar_ = gtk_tree_view_new_with_model(GTK_TREE_MODEL(sideStore_));
  gtk_style_context_add_class(gtk_widget_get_style_context(sidebar_), "wd-sidebar");
  gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(sidebar_), FALSE);
  gtk_tree_view_set_enable_search(GTK_TREE_VIEW(sidebar_), FALSE);
  GtkCellRenderer* r = gtk_cell_renderer_text_new();
  g_object_set(r, "ypad", 6, nullptr);
  GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes("Sections", r, "text", 0, "weight", 2, nullptr);
  gtk_tree_view_append_column(GTK_TREE_VIEW(sidebar_), c);
  gtk_tree_view_expand_all(GTK_TREE_VIEW(sidebar_));
  setAccName(sidebar_, "Sections");
  // The groups always stay open.
  g_signal_connect(sidebar_, "test-collapse-row", G_CALLBACK(+[](GtkTreeView*, GtkTreeIter*, GtkTreePath*, gpointer) -> gboolean {
                     return TRUE;
                   }),
                   nullptr);
  GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(sidebar_));
  gtk_tree_selection_set_mode(sel, GTK_SELECTION_BROWSE);
  g_signal_connect(sel, "changed", G_CALLBACK(+[](GtkTreeSelection* s, gpointer self) {
                     auto* a = static_cast<App*>(self);
                     if (a->syncingSidebar_) return;
                     GtkTreeModel* m = nullptr;
                     GtkTreeIter it;
                     if (!gtk_tree_selection_get_selected(s, &m, &it)) return;
                     int idx = -1;
                     gtk_tree_model_get(m, &it, 1, &idx, -1);
                     if (idx < 0) {  // a group heading shows its first page
                       GtkTreeIter child;
                       if (gtk_tree_model_iter_children(m, &child, &it)) gtk_tree_model_get(m, &child, 1, &idx, -1);
                     }
                     if (idx >= 0) a->showPage(idx, false);
                   }),
                   this);
  // Return on a section moves into its page.
  g_signal_connect(sidebar_, "row-activated", G_CALLBACK(+[](GtkTreeView*, GtkTreePath*, GtkTreeViewColumn*, gpointer self) {
                     auto* a = static_cast<App*>(self);
                     a->focusPage(a->currentPage());
                   }),
                   this);
  gtk_widget_show(sidebar_);
}

// ---- menus ---------------------------------------------------------------------------------------------

namespace {

struct MenuCtx {
  App* app;
  GtkAccelGroup* accel;
};

GtkWidget* submenu(GtkWidget* bar, const char* title) {
  GtkWidget* item = gtk_menu_item_new_with_mnemonic(title);
  GtkWidget* m = gtk_menu_new();
  gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), m);
  gtk_menu_shell_append(GTK_MENU_SHELL(bar), item);
  return m;
}

void separator(GtkWidget* menu) { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); }

}  // namespace

void App::buildMenus(GtkWidget* menubar, GtkAccelGroup* accel) {
  // An item that runs a command; key 0 = none.
  auto item = [this, accel](GtkWidget* menu, const char* title, const std::string& cmd, guint key,
                            GdkModifierType mods, bool check = false) {
    GtkWidget* it = check ? gtk_check_menu_item_new_with_mnemonic(title) : gtk_menu_item_new_with_mnemonic(title);
    auto* c = new std::string(cmd);
    g_object_set_data_full(G_OBJECT(it), "wd-cmd", c, [](gpointer p) { delete static_cast<std::string*>(p); });
    g_signal_connect(it, "activate", G_CALLBACK(+[](GtkMenuItem* mi, gpointer self) {
                       auto* a = static_cast<App*>(self);
                       if (a->syncingSidebar_) return;  // also set while menus are being brought up to date
                       auto* cmd = static_cast<std::string*>(g_object_get_data(G_OBJECT(mi), "wd-cmd"));
                       if (cmd) a->onMenu(*cmd);
                     }),
                     this);
    if (key) gtk_widget_add_accelerator(it, "activate", accel, key, mods, GTK_ACCEL_VISIBLE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    menuItems_[cmd] = it;
    return it;
  };
  const GdkModifierType C = GDK_CONTROL_MASK;
  const GdkModifierType N = (GdkModifierType)0;

  GtkWidget* file = submenu(menubar, "_File");
  item(file, "_Quit", "quit", GDK_KEY_q, C);

  GtkWidget* play = submenu(menubar, "_Playback");
  item(play, "_Play/Pause", "playpause", GDK_KEY_p, C);
  item(play, "_Stop", "stop", GDK_KEY_period, C);
  separator(play);
  item(play, "Pre_vious Favorite", "prev", GDK_KEY_bracketleft, C);
  item(play, "_Next Favorite", "next", GDK_KEY_bracketright, C);
  separator(play);
  item(play, "Volume _Up", "volup", GDK_KEY_Up, C);
  item(play, "Volume _Down", "voldown", GDK_KEY_Down, C);
  item(play, "_Mute", "mute", GDK_KEY_0, C, true);
  separator(play);
  item(play, "_Record", "record", GDK_KEY_r, C);
  item(play, "Open Recordings _Folder", "recfolder", 0, N);
  separator(play);
  item(play, "_What's Playing", "whats", GDK_KEY_i, C);
  g_signal_connect_swapped(play, "show", G_CALLBACK(+[](gpointer self) { static_cast<App*>(self)->updateMenus(); }), this);

  GtkWidget* station = submenu(menubar, "_Station");
  item(station, "Add Station by Add_ress...", "address", GDK_KEY_n, C);
  separator(station);
  item(station, "_Add to Favorites", "favorite", GDK_KEY_d, C);
  item(station, "Station _Details...", "details", 0, N);
  item(station, "_Copy Stream Address", "copy", 0, N);
  item(station, "Open Station _Website", "website", 0, N);
  g_signal_connect_swapped(station, "show", G_CALLBACK(+[](gpointer self) { static_cast<App*>(self)->updateMenus(); }), this);

  GtkWidget* sound = submenu(menubar, "S_ound");
  item(sound, "_Original Sound", "original", GDK_KEY_b, C, true);
  separator(sound);
  // Type of radio -> Brand -> Model, as on Now Playing.
  const auto& profs = wd::radioProfiles();
  for (auto& type : wd::radioTypes()) {
    if (type == wd::kOriginalProfileId) continue;
    std::string typeName = type;
    for (auto& c : wd::profileCategories())
      if (c.id == type) typeName = c.name;
    GtkWidget* typeItem = gtk_menu_item_new_with_label(typeName.c_str());
    GtkWidget* brands = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(typeItem), brands);
    for (auto& brand : wd::brandsOfType(type)) {
      GtkWidget* brandItem = gtk_menu_item_new_with_label(brand.c_str());
      GtkWidget* models = gtk_menu_new();
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(brandItem), models);
      for (size_t i : wd::modelsOf(type, brand)) {
        GtkWidget* mi = gtk_check_menu_item_new_with_label(wd::modelLabel(profs[i]).c_str());
        gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(mi), TRUE);
        g_object_set_data(G_OBJECT(mi), "wd-profile", GSIZE_TO_POINTER(i + 1));
        g_signal_connect(mi, "activate", G_CALLBACK(+[](GtkMenuItem* m, gpointer self) {
                           auto* a = static_cast<App*>(self);
                           if (a->syncingSidebar_) return;
                           size_t k = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(m), "wd-profile"));
                           const auto& ps = wd::radioProfiles();
                           if (k == 0 || k > ps.size()) return;
                           a->core.selectProfile(ps[k - 1].id);
                           a->announce(radioAnnouncement(ps[k - 1].id));
                         }),
                         this);
        gtk_menu_shell_append(GTK_MENU_SHELL(models), mi);
      }
      gtk_menu_shell_append(GTK_MENU_SHELL(brands), brandItem);
    }
    gtk_menu_shell_append(GTK_MENU_SHELL(sound), typeItem);
  }
  separator(sound);
  item(sound, "Reset to _Factory Sound", "resetsound", 0, N);
  item(sound, "_Adjust Radio Sound...", "page:sound", 0, N);
  g_signal_connect_swapped(sound, "show", G_CALLBACK(+[](gpointer self) { static_cast<App*>(self)->updateMenus(); }), this);
  soundMenuItem_ = sound;

  GtkWidget* go = submenu(menubar, "_Go");
  const auto& ps = wd::pages();
  std::string lastGroup;
  for (size_t i = 0; i < ps.size(); ++i) {
    if (!lastGroup.empty() && lastGroup != ps[i].group) separator(go);
    lastGroup = ps[i].group;
    std::string t = ps[i].title;
    // no mnemonic marks in page titles: escape any underscore
    std::string esc;
    for (char ch : t) esc += ch == '_' ? std::string("__") : std::string(1, ch);
    item(go, esc.c_str(), std::string("page:") + ps[i].id, keyForPage(ps[i].key), C);
  }

  GtkWidget* help = submenu(menubar, "_Help");
  item(help, (std::string(wd::kAppName) + " _Help").c_str(), "help", GDK_KEY_F1, N);
  separator(help);
  item(help, (std::string("_About ") + wd::kAppName).c_str(), "about", 0, N);
}

// Brings changing titles and check marks up to date (when a menu opens).
void App::updateMenus() {
  syncingSidebar_ = true;
  const auto& set = core.library().settings;
  if (GtkWidget* m = menuItems_["record"])
    gtk_menu_item_set_label(GTK_MENU_ITEM(m), core.isRecording() ? "Stop _Recording" : "_Record");
  if (GtkWidget* m = menuItems_["mute"]) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(m), set.muted);
  if (GtkWidget* m = menuItems_["original"]) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(m), set.bypass);
  wd::Station s;
  bool have = targetStation(s);
  if (GtkWidget* m = menuItems_["favorite"])
    gtk_menu_item_set_label(GTK_MENU_ITEM(m),
                            have && core.library().isFavorite(s) ? "_Remove from Favorites" : "_Add to Favorites");
  for (const char* k : {"details", "copy"})
    if (GtkWidget* m = menuItems_[k]) gtk_widget_set_sensitive(m, have);
  if (GtkWidget* m = menuItems_["website"]) gtk_widget_set_sensitive(m, have && !s.homepage.empty());
  // The radio playing is checked in the Sound menu.
  if (soundMenuItem_) {
    std::function<void(GtkWidget*)> walk = [&](GtkWidget* menu) {
      GList* kids = gtk_container_get_children(GTK_CONTAINER(menu));
      for (GList* l = kids; l; l = l->next) {
        GtkWidget* w = GTK_WIDGET(l->data);
        size_t k = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(w), "wd-profile"));
        if (k) {
          const auto& ps = wd::radioProfiles();
          bool on = k <= ps.size() && ps[k - 1].id == set.profileId;
          gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(w), on);
        } else if (GTK_IS_MENU_ITEM(w)) {
          GtkWidget* sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(w));
          if (sub) walk(sub);
        }
      }
      g_list_free(kids);
    };
    walk(soundMenuItem_);
  }
  syncingSidebar_ = false;
}

void App::onMenu(const std::string& cmd) {
  if (wd::startsWith(cmd, "page:")) {
    showPageById(cmd.substr(5), true);
    return;
  }
  wd::Station s;
  if (cmd == "quit") {
    deleteCb(window, nullptr, this);
  } else if (cmd == "playpause") {
    core.togglePlay();
  } else if (cmd == "stop") {
    core.stop();
    announce("Stopped.");
  } else if (cmd == "prev") {
    core.nextFavorite(-1);
  } else if (cmd == "next") {
    core.nextFavorite(1);
  } else if (cmd == "volup") {
    core.nudgeVolume(0.05f);
  } else if (cmd == "voldown") {
    core.nudgeVolume(-0.05f);
  } else if (cmd == "mute") {
    core.toggleMute();
  } else if (cmd == "whats") {
    announce(core.describeNowPlaying());
  } else if (cmd == "record") {
    core.toggleRecording();
  } else if (cmd == "recfolder") {
    core.openRecordingsFolder();
  } else if (cmd == "address") {
    addStationByAddress(*this);
  } else if (cmd == "favorite") {
    if (targetStation(s)) toggleFavorite(s);
    else announce("Choose a station first.");
  } else if (cmd == "details") {
    if (targetStation(s)) stationDetails(s);
  } else if (cmd == "copy") {
    if (targetStation(s)) copyStreamAddress(s);
  } else if (cmd == "website") {
    if (targetStation(s)) openWebsite(s);
  } else if (cmd == "original") {
    core.toggleOriginalSound();
  } else if (cmd == "resetsound") {
    core.resetAdjustments();
    announce("The radio sound is back to how it was sold.");
  } else if (cmd == "help") {
    showHelp(*this, wd::helpTextLinux());
  } else if (cmd == "about") {
    showAbout(*this);
  }
}

// ---- keys ---------------------------------------------------------------------------------------------

gboolean App::keyPressCb(GtkWidget*, GdkEventKey* ev, gpointer self) {
  auto* a = static_cast<App*>(self);
  GdkModifierType mods = (GdkModifierType)(ev->state & gtk_accelerator_get_default_mod_mask());
  switch (ev->keyval) {
    case GDK_KEY_F6:
      if (mods == 0) {
        a->cyclePane(1);
        return TRUE;
      }
      if (mods == GDK_SHIFT_MASK) {
        a->cyclePane(-1);
        return TRUE;
      }
      break;
    case GDK_KEY_ISO_Left_Tab:  // Shift+F6 arrives as F6 with Shift; nothing to do here
      break;
    case GDK_KEY_AudioPlay:
    case GDK_KEY_AudioPause:
      a->core.togglePlay();
      return TRUE;
    case GDK_KEY_AudioStop:
      a->core.stop();
      return TRUE;
    case GDK_KEY_AudioNext:
      a->core.nextFavorite(1);
      return TRUE;
    case GDK_KEY_AudioPrev:
      a->core.nextFavorite(-1);
      return TRUE;
  }
  return FALSE;
}

bool App::focusIsIn(GtkWidget* container) const {
  if (!window || !container) return false;
  GtkWidget* f = gtk_window_get_focus(GTK_WINDOW(window));
  return f && (f == container || gtk_widget_is_ancestor(f, container));
}

void App::focusPage(Page* p) {
  if (!p || !p->built()) return;
  GtkWidget* t = p->firstFocus();
  if (t && gtk_widget_get_visible(t) && gtk_widget_is_sensitive(t) && gtk_widget_get_mapped(t)) {
    gtk_widget_grab_focus(t);
    return;
  }
  gtk_widget_child_focus(p->widget(), GTK_DIR_TAB_FORWARD);
}

// F6 / Shift+F6: sidebar -> page -> player bar (when shown).
void App::cyclePane(int dir) {
  Page* p = currentPage();
  bool barVisible = gtk_widget_get_visible(barHost_) != FALSE;
  int cur = 0;
  if (p && p->built() && focusIsIn(p->widget())) cur = 1;
  else if (barVisible && focusIsIn(barHost_)) cur = 2;
  int n = barVisible ? 3 : 2;
  int next = (cur + (dir > 0 ? 1 : n - 1)) % n;
  if (next == 0) {
    gtk_widget_grab_focus(sidebar_);
  } else if (next == 1) {
    focusPage(p);
  } else {
    gtk_widget_child_focus(bar_->widget(), GTK_DIR_TAB_FORWARD);
  }
}

// ---- pages ---------------------------------------------------------------------------------------------

int App::pageIndex(const std::string& id) const {
  const auto& ps = wd::pages();
  for (size_t i = 0; i < ps.size(); ++i)
    if (id == ps[i].id) return (int)i;
  return -1;
}

Page* App::currentPage() const { return page(current_); }

void App::showPageById(const std::string& id, bool focus) {
  int i = pageIndex(id);
  if (i >= 0) showPage(i, focus);
}

void App::showPage(int index, bool focus) {
  Page* np = page(index);
  if (!np) return;
  if (index != current_) {
    Page* old = currentPage();
    bool focusWasInOld = old && old->built() && focusIsIn(old->widget());
    if (np->id() == "now" && focusIsIn(barHost_)) focusWasInOld = true;  // the bar hides
    GtkWidget* w = np->widget();
    if (old && old->built()) {
      old->onHide();
      gtk_container_remove(GTK_CONTAINER(host_), old->widget());
    }
    current_ = index;
    gtk_box_pack_start(GTK_BOX(host_), w, TRUE, TRUE, 0);
    gtk_widget_show(w);
    if (np->id() == "now")
      gtk_widget_hide(barHost_);
    else
      gtk_widget_show(barHost_);
    np->onShow();
    np->onTick(core.player().status());
    core.library().settings.lastPage = np->id();
    std::string title = std::string(wd::kAppName) + " - " + wd::pages()[(size_t)index].title;
    gtk_window_set_title(GTK_WINDOW(window), title.c_str());
    if (focusWasInOld && !focus) focus = true;  // never leave the focus on a hidden page
  }
  // Keep the sidebar on this page (a group heading showing its first page counts as in sync).
  if (index < (int)sidePaths_.size()) {
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(sidebar_));
    GtkTreeModel* m = nullptr;
    GtkTreeIter it;
    bool inSync = false;
    if (gtk_tree_selection_get_selected(sel, &m, &it)) {
      int idx = -1;
      gtk_tree_model_get(m, &it, 1, &idx, -1);
      if (idx == index) inSync = true;
      if (idx < 0) {
        GtkTreeIter child;
        if (gtk_tree_model_iter_children(m, &child, &it)) {
          gtk_tree_model_get(m, &child, 1, &idx, -1);
          inSync = idx == index;
        }
      }
    }
    if (!inSync) {
      syncingSidebar_ = true;
      GtkTreePath* p = gtk_tree_path_new_from_string(sidePaths_[(size_t)index].c_str());
      gtk_tree_view_set_cursor(GTK_TREE_VIEW(sidebar_), p, nullptr, FALSE);
      gtk_tree_path_free(p);
      syncingSidebar_ = false;
    }
  }
  if (focus) {
    // The page's widgets must be mapped before they can take the focus.
    while (gtk_events_pending()) gtk_main_iteration_do(FALSE);
    focusPage(np);
  }
}

// ---- tick ------------------------------------------------------------------------------------------------

gboolean App::tickCb(gpointer self) {
  static_cast<App*>(self)->onTick();
  return G_SOURCE_CONTINUE;
}

void App::onTick() {
  if (closing_) return;
  std::vector<std::string> lines = core.tick();
  if (!lines.empty()) {
    std::string all;
    for (auto& l : lines) {
      if (l.empty()) continue;
      if (!all.empty()) all += " ";
      all += l;
    }
    announce(all);
  }
  wd::PlayerStatus st = core.player().status();
  uint64_t v = core.library().version();
  if (v != libVersion_) {
    libVersion_ = v;
    for (auto& p : pages_)
      if (p->built()) p->onLibraryChanged();
    if (bar_) bar_->onLibraryChanged();
  }
  const auto& set = core.library().settings;
  wd::Adjustments a = core.adjustments();
  std::string sk = wd::format("%s|%d|%.3f|%.3f|%.3f|%.3f|%.3f|%d|%d|%.3f|%d", set.profileId.c_str(), set.bypass ? 1 : 0,
                              a.reception, a.tone, a.bass, a.noise, a.drive, a.room, a.battery, set.volume,
                              set.muted ? 1 : 0);
  if (sk != soundKey_) {
    soundKey_ = sk;
    for (auto& p : pages_)
      if (p->built()) p->onSoundChanged();
    if (bar_) bar_->onSoundChanged();
  }
  if (bar_) bar_->onTick(st);
  if (Page* p = currentPage()) p->onTick(st);
  wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
  std::string key = cur.key() + "|" + cur.favicon;
  if (key != logoKey_) {
    logoKey_ = key;
    requestLogo(cur);
  }
}

// ---- announcements -------------------------------------------------------------------------------------

void App::announce(const std::string& text) {
  if (text.empty() || !window) return;
  AtkObject* acc = gtk_widget_get_accessible(window);
  if (acc) {
    // ATK's "notification" (message, politeness), else the older "announcement" (message): at-spi2-atk turns
    // either into object:announcement, which Linda and Orca speak.
    static guint notifySig = g_signal_lookup("notification", ATK_TYPE_OBJECT);
    static guint announceSig = g_signal_lookup("announcement", ATK_TYPE_OBJECT);
    static bool notifyOk = [] {
      if (!notifySig) return false;
      GSignalQuery q;
      g_signal_query(notifySig, &q);
      return q.n_params == 2;
    }();
    if (notifyOk)
      g_signal_emit(acc, notifySig, 0, text.c_str(), (gint)ATK_LIVE_POLITE);
    else if (announceSig)
      g_signal_emit(acc, announceSig, 0, text.c_str());
  }
  if (core.library().settings.speakAloud) speakAloud(text);
}

void App::speakAloud(const std::string& text) {
  if (!speech_) {
    char* err = nullptr;
    speech_ = spd_open2("berry-burst-radio", "announcements", nullptr, SPD_MODE_THREADED, nullptr, 1, &err);
    if (!speech_) {
      wd::logf("Linux: Speech Dispatcher is not available: %s", err ? err : "unknown");
      free(err);
      return;
    }
  }
  spd_say(static_cast<SPDConnection*>(speech_), SPD_MESSAGE, text.c_str());
}

// ---- station actions -------------------------------------------------------------------------------------

void App::playStation(const wd::Station& s) {
  if (!s.empty()) core.play(s);
}

void App::toggleFavorite(const wd::Station& s) {
  if (s.empty()) return;
  if (core.library().isFavorite(s))
    core.removeFavorite(s);
  else
    core.addFavorite(s);
}

void App::stationDetails(const wd::Station& s) { showStationDetails(*this, s); }

void App::copyStreamAddress(const wd::Station& s) {
  std::string url = s.playUrl();
  if (url.empty()) return;
  GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  gtk_clipboard_set_text(cb, url.c_str(), -1);
  gtk_clipboard_store(cb);
  announce("Stream address copied.");
}

void App::openUri(const std::string& uri) {
  GError* e = nullptr;
  if (!gtk_show_uri_on_window(GTK_WINDOW(window), uri.c_str(), GDK_CURRENT_TIME, &e)) {
    wd::logf("Linux: couldn't open %s: %s", uri.c_str(), e ? e->message : "");
    announce("The web browser couldn't be opened.");
    if (e) g_error_free(e);
  }
}

void App::openWebsite(const wd::Station& s) {
  std::string url = wd::trim(s.homepage);
  std::string low = wd::toLower(url);
  if (!(wd::startsWith(low, "http://") || wd::startsWith(low, "https://"))) {
    announce("This station has no website listed.");
    return;
  }
  openUri(url);
}

bool App::targetStation(wd::Station& out) {
  Page* p = currentPage();
  if (p && p->built() && focusIsIn(p->widget()) && p->selectedStation(out) && !out.empty()) return true;
  out = core.currentStation();
  return !out.empty();
}

void App::showStationMenu(const wd::Station& s, GdkEvent* ev, GtkWidget* anchor) {
  if (s.empty()) return;
  GtkWidget* m = gtk_menu_new();
  auto add = [&](const char* title, std::function<void()> fn, bool enabled = true) {
    GtkWidget* it = gtk_menu_item_new_with_mnemonic(title);
    auto* f = new std::function<void()>(std::move(fn));
    g_object_set_data_full(G_OBJECT(it), "wd-fn", f, [](gpointer p) { delete static_cast<std::function<void()>*>(p); });
    g_signal_connect(it, "activate", G_CALLBACK(+[](GtkMenuItem* mi, gpointer) {
                       auto* f = static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(mi), "wd-fn"));
                       if (f && *f) {
                         // after the menu has closed, so a dialog it opens gets the focus
                         auto fn = *f;
                         g_app->post(fn);
                       }
                     }),
                     nullptr);
    gtk_widget_set_sensitive(it, enabled);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), it);
  };
  wd::Station st = s;
  add("_Play", [this, st] { playStation(st); });
  add(core.library().isFavorite(s) ? "_Remove from Favorites" : "_Add to Favorites", [this, st] { toggleFavorite(st); });
  add("Station _Details...", [this, st] { stationDetails(st); });
  add("_Copy Stream Address", [this, st] { copyStreamAddress(st); });
  add("Open Station _Website", [this, st] { openWebsite(st); }, !s.homepage.empty());
  gtk_widget_show_all(m);
  gtk_menu_attach_to_widget(GTK_MENU(m), anchor ? anchor : window, nullptr);
  g_signal_connect(m, "deactivate", G_CALLBACK(+[](GtkMenuShell* sh, gpointer) {
                     // destroyed once it has closed (after any item ran)
                     g_idle_add([](gpointer w) -> gboolean {
                       gtk_widget_destroy(GTK_WIDGET(w));
                       return G_SOURCE_REMOVE;
                     }, sh);
                   }),
                   nullptr);
  if (ev) {
    gtk_menu_popup_at_pointer(GTK_MENU(m), ev);
  } else {
    gtk_menu_popup_at_widget(GTK_MENU(m), anchor ? anchor : window, GDK_GRAVITY_CENTER, GDK_GRAVITY_NORTH_WEST, nullptr);
    gtk_menu_shell_select_first(GTK_MENU_SHELL(m), FALSE);
  }
}

// ---- shared directory data -------------------------------------------------------------------------------

void App::loadFacets(int which) {
  if (loading_[which]) return;
  loading_[which] = true;
  auto res = std::make_shared<std::vector<wd::Facet>>();
  auto err = std::make_shared<std::string>();
  wd::Directory* d = &core.directory();
  core.runAsync(
      [d, which, res, err] {
        bool ok = which == 0 ? d->countries(*res, *err) : which == 1 ? d->tags(*res, *err, 400) : d->languages(*res, *err);
        if (!ok) {
          wd::logf("Linux: loading %s failed: %s", which == 0 ? "countries" : which == 1 ? "genres" : "languages",
                   err->c_str());
          res->clear();
        }
      },
      [this, which, res] {
        loading_[which] = false;
        if (!res->empty()) {
          if (which == 0) {
            countries = *res;
            countriesLoaded = true;
          } else if (which == 1) {
            tags = *res;
            tagsLoaded = true;
          } else {
            languages = *res;
            languagesLoaded = true;
          }
        }
        std::vector<std::function<void()>> w;
        w.swap(waiting_[which]);
        for (auto& f : w)
          if (f) f();
      });
}

void App::withCountries(std::function<void()> then) {
  if (countriesLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[0].push_back(std::move(then));
  loadFacets(0);
}

void App::withTags(std::function<void()> then) {
  if (tagsLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[1].push_back(std::move(then));
  loadFacets(1);
}

void App::withLanguages(std::function<void()> then) {
  if (languagesLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[2].push_back(std::move(then));
  loadFacets(2);
}

void App::withStates(const std::string& code, std::function<void(const std::vector<wd::Facet>&)> then) {
  if (code.empty()) {
    then(std::vector<wd::Facet>());
    return;
  }
  auto it = states_.find(code);
  if (it != states_.end()) {
    then(it->second);
    return;
  }
  auto res = std::make_shared<std::vector<wd::Facet>>();
  auto ok = std::make_shared<bool>(false);
  wd::Directory* d = &core.directory();
  core.runAsync(
      [d, code, res, ok] {
        std::string err;
        *ok = d->states(code, *res, err);
        if (!*ok) wd::logf("Linux: loading the states of %s failed: %s", code.c_str(), err.c_str());
      },
      [this, code, res, ok, then] {
        std::vector<wd::Facet> clean;
        for (auto& f : *res)
          if (!wd::trim(f.name).empty() && f.stationCount >= 2) clean.push_back(f);
        std::sort(clean.begin(), clean.end(), [](const wd::Facet& a, const wd::Facet& b) {
          return wd::toLower(facetText(a)) < wd::toLower(facetText(b));
        });
        if (*ok) states_[code] = clean;
        then(clean);
      });
}

std::string App::countryName(const std::string& code) const {
  for (auto& c : countries)
    if (wd::iequals(c.code, code)) return c.display.empty() ? c.name : c.display;
  return code;
}

// ---- logo ------------------------------------------------------------------------------------------------

// Worker thread: any image gdk-pixbuf reads, at most box x box, with rounded corners.
static GdkPixbuf* decodeLogo(const std::string& bytes, int box) {
  GdkPixbufLoader* ld = gdk_pixbuf_loader_new();
  GError* e = nullptr;
  bool ok = gdk_pixbuf_loader_write(ld, (const guchar*)bytes.data(), bytes.size(), &e);
  if (e) {
    g_error_free(e);
    e = nullptr;
  }
  ok = gdk_pixbuf_loader_close(ld, &e) && ok;
  if (e) g_error_free(e);
  GdkPixbuf* src = ok ? gdk_pixbuf_loader_get_pixbuf(ld) : nullptr;
  GdkPixbuf* out = nullptr;
  if (src) {
    int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src);
    if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
      double scale = std::min((double)box / w, (double)box / h);
      int tw = std::max(1, (int)std::lround(w * scale)), th = std::max(1, (int)std::lround(h * scale));
      cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
      cairo_t* cr = cairo_create(surf);
      double r = std::max(2.0, std::min(tw, th) / 7.0);
      cairo_new_sub_path(cr);
      cairo_arc(cr, tw - r, r, r, -M_PI / 2, 0);
      cairo_arc(cr, tw - r, th - r, r, 0, M_PI / 2);
      cairo_arc(cr, r, th - r, r, M_PI / 2, M_PI);
      cairo_arc(cr, r, r, r, M_PI, 3 * M_PI / 2);
      cairo_close_path(cr);
      cairo_clip(cr);
      cairo_scale(cr, scale, scale);
      gdk_cairo_set_source_pixbuf(cr, src, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
      cairo_paint(cr);
      cairo_destroy(cr);
      out = gdk_pixbuf_get_from_surface(surf, 0, 0, tw, th);
      cairo_surface_destroy(surf);
    }
  }
  g_object_unref(ld);
  return out;
}

void App::requestLogo(const wd::Station& s) {
  int gen = ++logoGen_;
  if (logo) {
    g_object_unref(logo);
    logo = nullptr;
    for (auto& p : pages_)
      if (p->built()) p->onLogoChanged();
  }
  std::string url = wd::trim(s.favicon);
  std::string low = wd::toLower(url);
  if (url.empty() || !(wd::startsWith(low, "http://") || wd::startsWith(low, "https://"))) return;
  auto res = std::make_shared<GdkPixbuf*>(nullptr);
  core.runAsync(
      [url, res] {
        wd::HttpRequest r;
        r.url = url;
        r.connectTimeoutMs = 6000;
        r.readTimeoutMs = 6000;
        std::string data, err;
        if (!wd::httpFetch(r, data, err, 1u << 20) || data.empty()) return;
        *res = decodeLogo(data, 96);
      },
      [this, gen, res] {
        if (gen != logoGen_ || closing_ || !*res) {
          if (*res) g_object_unref(*res);
          return;
        }
        if (logo) g_object_unref(logo);
        logo = *res;
        for (auto& p : pages_)
          if (p->built()) p->onLogoChanged();
      });
}

// ---- window frame and closing ------------------------------------------------------------------------------

void App::saveWindowFrame() {
  if (!window) return;
  int x = 0, y = 0, w = 0, h = 0;
  gtk_window_get_position(GTK_WINDOW(window), &x, &y);
  gtk_window_get_size(GTK_WINDOW(window), &w, &h);
  bool maxed = gtk_window_is_maximized(GTK_WINDOW(window));
  core.library().settings.windowFrame = wd::format("%d,%d,%d,%d,%d", x, y, w, h, maxed ? 1 : 0);
}

void App::restoreWindowFrame() {
  int x = 0, y = 0, w = 0, h = 0, mx = 0;
  const std::string& f = core.library().settings.windowFrame;
  if (f.empty() || sscanf(f.c_str(), "%d,%d,%d,%d,%d", &x, &y, &w, &h, &mx) != 5) return;
  if (w < 600 || h < 400 || w > 20000 || h > 20000) return;
  gtk_window_set_default_size(GTK_WINDOW(window), w, h);
  GdkDisplay* d = gdk_display_get_default();
  if (d && gdk_display_get_monitor_at_point(d, x + 40, y + 40)) gtk_window_move(GTK_WINDOW(window), x, y);
  if (mx) gtk_window_maximize(GTK_WINDOW(window));
}

gboolean App::deleteCb(GtkWidget*, GdkEvent*, gpointer self) {
  auto* a = static_cast<App*>(self);
  if (a->closing_) return TRUE;
  a->closing_ = true;
  if (a->tickTimer_) g_source_remove(a->tickTimer_);
  a->tickTimer_ = 0;
  a->saveWindowFrame();
  gtk_widget_hide(a->window);  // shutting down can wait for a slow connection to time out
  while (gtk_events_pending()) gtk_main_iteration_do(FALSE);
  a->core.shutdown();
  gtk_main_quit();
  return TRUE;
}

}  // namespace wdl
