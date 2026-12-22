// Berry Burst Radio for Linux — dialogs: Station Details, Rename Favorite, Add Station by Address, Help, About and
// the folder chooser. Standard modal GTK dialogs, so Tab, Return, Escape and screen readers work as everywhere.
#include <memory>

#include "catalog.h"
#include "ui.h"

namespace wdl {
namespace {

enum Response { kPlay = 1, kFavorite, kWebsite, kCopy, kAdd, kChecked };

GtkWidget* newDialog(App& app, const std::string& title) {
  GtkWidget* d = gtk_dialog_new();
  gtk_window_set_title(GTK_WINDOW(d), title.c_str());
  gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(app.window));
  gtk_window_set_modal(GTK_WINDOW(d), TRUE);
  gtk_window_set_destroy_with_parent(GTK_WINDOW(d), TRUE);
  GtkWidget* area = gtk_dialog_get_content_area(GTK_DIALOG(d));
  gtk_container_set_border_width(GTK_CONTAINER(area), 16);
  gtk_box_set_spacing(GTK_BOX(area), 12);
  return d;
}

GtkWidget* content(GtkWidget* d) { return gtk_dialog_get_content_area(GTK_DIALOG(d)); }

// The text view inside a makeReadOnlyText scroller, with the caret at the start (screen readers then read it line by
// line instead of announcing one huge selection).
GtkWidget* textViewOf(GtkWidget* scroller) { return gtk_bin_get_child(GTK_BIN(scroller)); }

void setText(GtkWidget* scroller, const std::string& text) {
  GtkTextBuffer* b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textViewOf(scroller)));
  gtk_text_buffer_set_text(b, text.c_str(), -1);
  GtkTextIter start;
  gtk_text_buffer_get_start_iter(b, &start);
  gtk_text_buffer_place_cursor(b, &start);
}

std::string detailsText(App& app, const wd::Station& s) {
  wd::Library& lib = app.core.library();
  std::string t;
  auto line = [&](const std::string& label, const std::string& value) {
    if (!wd::trim(value).empty()) t += label + ": " + value + "\n";
  };
  line("Name", s.name);
  int fav = lib.findFavorite(s);
  if (fav >= 0 && !lib.favorites[(size_t)fav].customName.empty()) line("Your name for it", lib.favorites[(size_t)fav].customName);
  line("Location", s.location());
  line("Language", wd::titleCase(s.language));
  line("Genre", s.genre(8));
  line("Quality", s.quality());
  line("HD Radio channel", s.hdChannel());
  line("Website", s.homepage);
  line("Stream address", s.playUrl());
  if (!s.url.empty() && s.url != s.playUrl()) line("Listed address", s.url);
  if (!s.uuid.empty()) {
    t += wd::format("Votes: %d. Plays counted by the directory: %d.\n", s.votes, s.clickCount);
    t += std::string("Directory check: ") +
         (s.lastCheckOk ? "the stream worked when last checked." : "the stream failed its last check.") + "\n";
    line("Last changed in the directory", s.lastChange.substr(0, 10));
    line("Directory id", s.uuid);
  }
  if (fav >= 0) {
    line("In Favorites since", lib.favorites[(size_t)fav].added > 0 ? wd::isoDate(lib.favorites[(size_t)fav].added) : "");
    line("Note", lib.favorites[(size_t)fav].note);
  }
  return t;
}

}  // namespace

void showStationDetails(App& app, const wd::Station& st) {
  if (st.empty()) return;
  wd::Station s = st;
  GtkWidget* d = newDialog(app, "Station Details: " + app.core.library().displayName(s));
  gtk_window_set_default_size(GTK_WINDOW(d), 640, 460);
  GtkWidget* text = makeReadOnlyText("Station details", "", 300);
  gtk_box_pack_start(GTK_BOX(content(d)), text, TRUE, TRUE, 0);
  setText(text, detailsText(app, s));
  gtk_dialog_add_button(GTK_DIALOG(d), "_Play", kPlay);
  GtkWidget* fav = gtk_dialog_add_button(GTK_DIALOG(d), "", kFavorite);
  GtkWidget* web = gtk_dialog_add_button(GTK_DIALOG(d), "Open _Website", kWebsite);
  gtk_dialog_add_button(GTK_DIALOG(d), "_Copy Stream Address", kCopy);
  gtk_dialog_add_button(GTK_DIALOG(d), "_Close", GTK_RESPONSE_CLOSE);
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CLOSE);
  gtk_widget_set_sensitive(web, !wd::trim(s.homepage).empty());
  auto favTitle = [&app, &s] { return app.core.library().isFavorite(s) ? "_Remove from Favorites" : "_Add to Favorites"; };
  gtk_button_set_label(GTK_BUTTON(fav), favTitle());
  gtk_button_set_use_underline(GTK_BUTTON(fav), TRUE);
  gtk_widget_show_all(d);
  gtk_widget_grab_focus(textViewOf(text));
  for (;;) {
    int r = gtk_dialog_run(GTK_DIALOG(d));
    if (r == kPlay) {
      app.playStation(s);
      break;
    }
    if (r == kFavorite) {
      app.toggleFavorite(s);
      gtk_button_set_label(GTK_BUTTON(fav), favTitle());
      setText(text, detailsText(app, s));
      continue;
    }
    if (r == kWebsite) {
      app.openWebsite(s);
      continue;
    }
    if (r == kCopy) {
      app.copyStreamAddress(s);
      continue;
    }
    break;  // Close, Escape or the window closed
  }
  gtk_widget_destroy(d);
}

bool askFavoriteName(App& app, const std::string& current, std::string& out) {
  GtkWidget* d = newDialog(app, "Rename Favorite");
  GtkWidget* entry = makeEntry("Name");
  gtk_entry_set_max_length(GTK_ENTRY(entry), 120);
  gtk_entry_set_text(GTK_ENTRY(entry), current.c_str());
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  gtk_box_pack_start(GTK_BOX(content(d)), labelled("_Name", entry), FALSE, FALSE, 0);
  GtkWidget* hint = makeLabel("Leave it empty to use the station's own name.", "dim-label");
  gtk_box_pack_start(GTK_BOX(content(d)), hint, FALSE, FALSE, 0);
  setAccDescription(entry, "Leave it empty to use the station's own name.");
  gtk_dialog_add_button(GTK_DIALOG(d), "_Cancel", GTK_RESPONSE_CANCEL);
  gtk_dialog_add_button(GTK_DIALOG(d), "_OK", GTK_RESPONSE_OK);
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
  gtk_widget_show_all(d);
  gtk_widget_grab_focus(entry);  // selects all of it, ready to type over
  int r = gtk_dialog_run(GTK_DIALOG(d));
  bool ok = r == GTK_RESPONSE_OK;
  if (ok) out = entryText(entry);
  gtk_widget_destroy(d);
  return ok;
}

void addStationByAddress(App& app) {
  struct State {
    bool checking = false, closed = false;
    std::string failedAddress;  // the address that last didn't answer
    wd::Station failedStation;  // what is added anyway when Add Station is pressed again
    wd::Station okStation;      // the stream answered: added once the dialog closes
  };
  auto st = std::make_shared<State>();
  GtkWidget* d = newDialog(app, "Add Station by Address");
  gtk_window_set_default_size(GTK_WINDOW(d), 560, -1);
  GtkWidget* area = content(d);
  gtk_box_pack_start(GTK_BOX(area),
                     makeLabel("Type or paste the address of an internet radio stream, such as your own station. " +
                               std::string(wd::kAppName) + " checks that it plays, then adds it to Favorites."),
                     FALSE, FALSE, 0);
  GtkWidget* addr = makeEntry("Stream address", "http://radio.example.com:8000/live");
  gtk_entry_set_max_length(GTK_ENTRY(addr), 2000);
  gtk_entry_set_activates_default(GTK_ENTRY(addr), TRUE);
  gtk_box_pack_start(GTK_BOX(area), labelled("Stream _address", addr, false), FALSE, FALSE, 0);
  GtkWidget* name = makeEntry("Name, optional");
  gtk_entry_set_max_length(GTK_ENTRY(name), 120);
  gtk_entry_set_activates_default(GTK_ENTRY(name), TRUE);
  gtk_box_pack_start(GTK_BOX(area), labelled("_Name (optional)", name, false), FALSE, FALSE, 0);
  setAccName(name, "Name, optional");
  GtkWidget* play = makeCheck("_Play it now", true, nullptr);
  gtk_button_set_use_underline(GTK_BUTTON(play), TRUE);
  gtk_box_pack_start(GTK_BOX(area), play, FALSE, FALSE, 0);
  GtkWidget* status = makeLabel("");
  gtk_box_pack_start(GTK_BOX(area), status, FALSE, FALSE, 0);
  gtk_dialog_add_button(GTK_DIALOG(d), "_Cancel", GTK_RESPONSE_CANCEL);
  gtk_dialog_add_button(GTK_DIALOG(d), "Add _Station", kAdd);
  gtk_dialog_set_default_response(GTK_DIALOG(d), kAdd);
  gtk_widget_show_all(d);
  gtk_widget_grab_focus(addr);

  App* a = &app;
  auto setStatus = [a, status](const std::string& text) {
    setLabelText(status, text);
    a->announce(text);
  };
  bool add = false;
  wd::Station toAdd;
  for (;;) {
    int r = gtk_dialog_run(GTK_DIALOG(d));
    if (r == kChecked) {  // the check finished and the stream plays
      add = true;
      toAdd = st->okStation;
      break;
    }
    if (r != kAdd) break;  // Cancel, Escape or the window closed
    if (st->checking) continue;
    std::string typed = entryText(addr);
    std::string nm = entryText(name);
    if (!st->failedAddress.empty() && typed == st->failedAddress) {  // pressed again: add it anyway
      toAdd = st->failedStation;
      if (!wd::cleanText(nm).empty()) toAdd.name = wd::cleanText(nm);
      add = true;
      break;
    }
    st->checking = true;
    setStatus("Checking the stream...");
    a->core.checkStreamAddress(typed, nm, [st, setStatus, typed, d, addr](const wd::AppCore::AddressCheck& res) {
      st->checking = false;
      if (st->closed) return;
      if (res.ok) {
        st->okStation = res.station;
        gtk_dialog_response(GTK_DIALOG(d), kChecked);
        return;
      }
      if (res.station.empty()) {  // not an address at all
        setStatus(res.error);
        gtk_widget_grab_focus(addr);
        return;
      }
      st->failedAddress = typed;
      st->failedStation = res.station;
      setStatus(res.error + " Check the address, or press Add Station again to add it anyway.");
    });
  }
  bool playNow = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(play)) != FALSE;
  st->closed = true;
  gtk_widget_destroy(d);
  if (add) a->core.addStationByAddress(toAdd, playNow);
}

void showHelp(App& app, const std::string& text) {
  GtkWidget* d = newDialog(app, std::string(wd::kAppName) + " Help");
  gtk_window_set_default_size(GTK_WINDOW(d), 720, 560);
  GtkWidget* t = makeReadOnlyText("Help", "", 400);
  gtk_box_pack_start(GTK_BOX(content(d)), t, TRUE, TRUE, 0);
  setText(t, text);
  gtk_dialog_add_button(GTK_DIALOG(d), "_Close", GTK_RESPONSE_CLOSE);
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CLOSE);
  gtk_widget_show_all(d);
  gtk_widget_grab_focus(textViewOf(t));
  gtk_dialog_run(GTK_DIALOG(d));
  gtk_widget_destroy(d);
}

void showAbout(App& app) {
  std::string name = wd::kAppName;
  std::string t = name + " " + wd::kAppVersion +
                  "\n\nLive radio from all over the world, with the sound of real radios.\n\n"
                  "Stations: the radio-browser.info directory (free and open), plus " + wd::catalogSummary() +
                  ".\nYour favorites and settings: " + app.core.library().path();
  GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
                                        "%s", t.c_str());
  gtk_window_set_title(GTK_WINDOW(d), ("About " + name).c_str());
  gtk_dialog_run(GTK_DIALOG(d));
  gtk_widget_destroy(d);
}

bool chooseFolder(App& app, const std::string& title, const std::string& current, std::string& out) {
  GtkWidget* d = gtk_file_chooser_dialog_new(title.c_str(), GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
                                             "_Cancel", GTK_RESPONSE_CANCEL, "C_hoose", GTK_RESPONSE_ACCEPT, nullptr);
  gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
  gtk_file_chooser_set_create_folders(GTK_FILE_CHOOSER(d), TRUE);
  if (!current.empty()) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d), current.c_str());
  bool ok = false;
  if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
    gchar* f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
    if (f) {
      out = f;
      ok = true;
      g_free(f);
    }
  }
  gtk_widget_destroy(d);
  return ok;
}

}  // namespace wdl
