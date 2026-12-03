#include "sc_vp37_cal_tab.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../config.h"
#include "sc_core.h"
#include "sc_i18n.h"
#include "sc_protocol.h"
#include "sc_text.h"
#include "sc_time.h"
#include "sc_vp37_cal.h"

/* ── Wire tokens shown to the operator ─────────────────────────────── */

typedef struct {
  const char *token;
  ScI18nKey key;
} TokenLabel;

static const TokenLabel k_result_labels[] = {
    {SC_VP37_CAL_RESULT_OK, SC_I18N_VP37_CAL_RESULT_OK},
    {SC_VP37_CAL_RESULT_ALREADY, SC_I18N_VP37_CAL_RESULT_ALREADY},
    {SC_VP37_CAL_RESULT_BASELINE, SC_I18N_VP37_CAL_RESULT_BASELINE},
    {SC_VP37_CAL_RESULT_PID, SC_I18N_VP37_CAL_RESULT_PID},
    {SC_VP37_CAL_RESULT_FAILED, SC_I18N_VP37_CAL_RESULT_FAILED},
    {SC_VP37_CAL_RESULT_INTERRUPTED, SC_I18N_VP37_CAL_RESULT_INTERRUPTED},
    {SC_VP37_CAL_RESULT_OUTPUT, SC_I18N_VP37_CAL_RESULT_OUTPUT},
};

static const TokenLabel k_source_labels[] = {
    {SC_VP37_CAL_SOURCE_NONE, SC_I18N_VP37_CAL_SOURCE_NONE},
    {SC_VP37_CAL_SOURCE_MEASURED, SC_I18N_VP37_CAL_SOURCE_MEASURED},
    {SC_VP37_CAL_SOURCE_LEARNED, SC_I18N_VP37_CAL_SOURCE_LEARNED},
    {SC_VP37_CAL_SOURCE_REUSED, SC_I18N_VP37_CAL_SOURCE_REUSED},
};

/* Translated text of @p token, or the token itself when it is unknown. */
static const char *token_text(const TokenLabel *labels, size_t count,
                              const char *token) {
  for (size_t i = 0u; i < count; ++i) {
    if (strcmp(labels[i].token, token) == 0) {
      return sc_i18n_string_get(labels[i].key);
    }
  }
  return token;
}

/* ── State ─────────────────────────────────────────────────────────── */

typedef enum {
  PENDING_NONE = 0,
  PENDING_CLEAR,
  PENDING_RUN,
} PendingAction;

typedef struct {
  AppState *state;
  size_t module_index;
  GtkWidget *root;
  GtkWidget *state_label;
  GtkWidget *result_label;
  GtkWidget *source_label;
  GtkWidget *axis_label;
  GtkWidget *stored_label;
  GtkWidget *reference_label;
  GtkWidget *refresh_button;
  GtkWidget *clear_button;
  GtkWidget *run_button;
  GtkWidget *confirm_bar;
  GtkWidget *confirm_label;
  GtkWidget *message;
  guint poll_id;
  PendingAction pending;
  /* A forced calibration accepted here that has not settled yet. */
  bool following;
  uint64_t follow_started_ms;
  bool have_status;
  ScVp37CalStatus status;
} Vp37CalTab;

static void vp37_cal_tab_free(gpointer data) {
  Vp37CalTab *t = (Vp37CalTab *)data;
  if (t == NULL) {
    return;
  }
  if (t->poll_id != 0u) {
    g_source_remove(t->poll_id);
  }
  g_free(t);
}

static void set_message(Vp37CalTab *t, const char *text) {
  gtk_label_set_text(GTK_LABEL(t->message), (text != NULL) ? text : "");
}

/* ── Status panel ──────────────────────────────────────────────────── */

static void update_sensitivity(Vp37CalTab *t) {
  const bool settled = t->have_status && !t->following &&
                       t->status.state != SC_VP37_CAL_CALIBRATING;
  const bool idle = t->pending == PENDING_NONE;
  gtk_widget_set_sensitive(t->refresh_button, !t->following);
  gtk_widget_set_sensitive(t->clear_button,
                           settled && idle && t->status.stored);
  gtk_widget_set_sensitive(t->run_button, settled && idle);
  gtk_widget_set_visible(t->confirm_bar, !idle);
}

static void render_status(Vp37CalTab *t, const ScVp37CalStatus *status) {
  t->status = *status;
  t->have_status = true;

  ScI18nKey state_key = SC_I18N_VP37_CAL_STATE_STOPPED;
  if (status->state == SC_VP37_CAL_CALIBRATING) {
    state_key = SC_I18N_VP37_CAL_STATE_CALIBRATING;
  } else if (status->state == SC_VP37_CAL_READY) {
    state_key = SC_I18N_VP37_CAL_STATE_READY;
  }
  char *markup =
      g_markup_printf_escaped("<b>%s</b>", sc_i18n_string_get(state_key));
  gtk_label_set_markup(GTK_LABEL(t->state_label), markup);
  g_free(markup);

  char text[256];
  if (strcmp(status->result, SC_VP37_CAL_RESULT_NONE) == 0) {
    (void)snprintf(text, sizeof(text), "%s",
                   sc_i18n_string_get(SC_I18N_VP37_CAL_NO_ATTEMPT));
  } else {
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_RESULT_FMT),
                   token_text(k_result_labels, G_N_ELEMENTS(k_result_labels),
                              status->result),
                   (unsigned)status->attempts);
  }
  gtk_label_set_text(GTK_LABEL(t->result_label), text);

  (void)snprintf(text, sizeof(text),
                 sc_i18n_string_get(SC_I18N_VP37_CAL_SOURCE_FMT),
                 token_text(k_source_labels, G_N_ELEMENTS(k_source_labels),
                            status->source));
  gtk_label_set_text(GTK_LABEL(t->source_label), text);

  text[0] = '\0';
  if (status->axis_valid) {
    (void)snprintf(
        text, sizeof(text), sc_i18n_string_get(SC_I18N_VP37_CAL_AXIS_FMT),
        (int)status->min_hz, (int)status->mid_hz, (int)status->max_hz);
  }
  gtk_label_set_text(GTK_LABEL(t->axis_label), text);

  gtk_label_set_text(GTK_LABEL(t->stored_label),
                     sc_i18n_string_get(status->stored
                                            ? SC_I18N_VP37_CAL_STORED_YES
                                            : SC_I18N_VP37_CAL_STORED_NO));

  text[0] = '\0';
  if (status->reference_valid) {
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_REFERENCE_FMT),
                   (int)status->rest_hz, (int)status->top_hz,
                   (double)status->ft_x10 / 10.0);
  }
  gtk_label_set_text(GTK_LABEL(t->reference_label), text);
}

/* The forced run settled or ran out of time: say how it ended. */
static void finish_following(Vp37CalTab *t, const ScVp37CalStatus *status) {
  t->following = false;
  char text[400];
  if (status == NULL) {
    set_message(t, sc_i18n_string_get(SC_I18N_VP37_CAL_TIMEOUT));
    return;
  }
  const char *result = token_text(
      k_result_labels, G_N_ELEMENTS(k_result_labels), status->result);
  if (status->state == SC_VP37_CAL_READY) {
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_RUN_DONE_FMT), result);
  } else {
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_RUN_STOPPED_FMT),
                   result);
  }
  set_message(t, text);
}

/* Read and show the status; false when it could not be read. While a forced
 * run is followed, a failed read only means that the ECU still calibrates. */
static bool refresh_status(Vp37CalTab *t) {
  ScVp37CalStatus status;
  char err[512];
  err[0] = '\0';
  const bool read = sc_vp37_cal_get_status(&t->state->core, t->module_index,
                                           &status, err, sizeof(err));
  const bool timed_out =
      t->following && (sc_time_monotonic_ms() - t->follow_started_ms >=
                       (uint64_t)SC_VP37_CAL_WAIT_TIMEOUT_MS);
  if (read && status.supported) {
    render_status(t, &status);
    if (t->following && status.state != SC_VP37_CAL_CALIBRATING) {
      finish_following(t, &status);
    } else if (timed_out) {
      finish_following(t, NULL);
    }
  } else if (t->following && !timed_out) {
    set_message(t, sc_i18n_string_get(SC_I18N_VP37_CAL_WAITING));
  } else if (t->following) {
    finish_following(t, NULL);
  } else {
    char text[640];
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_LOAD_FAILED_FMT),
                   read ? sc_i18n_string_get(SC_I18N_VP37_CAL_NONE) : err);
    set_message(t, text);
  }
  update_sensitivity(t);
  return read && status.supported;
}

static gboolean on_poll(gpointer user_data) {
  Vp37CalTab *t = (Vp37CalTab *)user_data;
  const AppState *s = t->state;
  if (!s->connected || s->detection_in_progress || s->flash_in_progress) {
    return G_SOURCE_CONTINUE;
  }
  if (!t->following && !gtk_widget_get_mapped(t->root)) {
    return G_SOURCE_CONTINUE;
  }
  (void)refresh_status(t);
  return G_SOURCE_CONTINUE;
}

/* ── Actions ───────────────────────────────────────────────────────── */

static bool authenticate(Vp37CalTab *t, char *port, size_t port_size) {
  const ScModuleStatus *st =
      sc_core_module_status(&t->state->core, t->module_index);
  char err[512];
  err[0] = '\0';
  if (st == NULL || !st->detected || st->port_path[0] == '\0') {
    sc_text_copy(err, sizeof(err), "module not detected");
  } else if (sc_core_authenticate(&t->state->core.transport, st->port_path, err,
                                  sizeof(err)) == SC_AUTH_OK) {
    sc_text_copy(port, port_size, st->port_path);
    return true;
  }
  char text[640];
  (void)snprintf(text, sizeof(text),
                 sc_i18n_string_get(SC_I18N_VALUES_AUTH_FAILED_FMT), err);
  set_message(t, text);
  return false;
}

/* Reason for a refused request in the operator's words. */
static void refusal_text(ScVp37CalActionStatus status, const char *err,
                         char *out, size_t out_size) {
  const char *reason = err;
  if (status == SC_VP37_CAL_ACTION_ERR_ENGINE_RUNNING) {
    reason = sc_i18n_string_get(SC_I18N_TESTS_ENGINE_RUNNING);
  } else if (status == SC_VP37_CAL_ACTION_ERR_BUSY) {
    reason = sc_i18n_string_get(SC_I18N_VP37_CAL_BUSY);
  } else if (status == SC_VP37_CAL_ACTION_ERR_STORAGE_FAILED) {
    reason = sc_i18n_string_get(SC_I18N_VP37_CAL_STORAGE_FAILED);
  } else if (status == SC_VP37_CAL_ACTION_ERR_UNSUPPORTED) {
    reason = sc_i18n_string_get(SC_I18N_VP37_CAL_NONE);
  }
  (void)snprintf(out, out_size, sc_i18n_string_get(SC_I18N_TESTS_REFUSED_FMT),
                 reason);
}

static void run_clear(Vp37CalTab *t) {
  char port[SC_PORT_PATH_MAX];
  if (!authenticate(t, port, sizeof(port))) {
    return;
  }
  char err[512];
  err[0] = '\0';
  const ScVp37CalActionStatus rc =
      sc_vp37_cal_clear(&t->state->core.transport, port, err, sizeof(err));
  if (rc != SC_VP37_CAL_ACTION_OK) {
    char text[640];
    refusal_text(rc, err, text, sizeof(text));
    set_message(t, text);
    return;
  }
  (void)refresh_status(t);
  set_message(t, sc_i18n_string_get(SC_I18N_VP37_CAL_CLEARED));
}

static void run_calibration(Vp37CalTab *t) {
  char port[SC_PORT_PATH_MAX];
  if (!authenticate(t, port, sizeof(port))) {
    return;
  }
  char err[512];
  err[0] = '\0';
  const ScVp37CalActionStatus rc =
      sc_vp37_cal_run(&t->state->core.transport, port, err, sizeof(err));
  if (rc != SC_VP37_CAL_ACTION_OK) {
    char text[640];
    refusal_text(rc, err, text, sizeof(text));
    set_message(t, text);
    return;
  }
  /* The next polls run into the attempt; the ECU answers once it ends. */
  t->following = true;
  t->follow_started_ms = sc_time_monotonic_ms();
  t->status.state = SC_VP37_CAL_CALIBRATING;
  set_message(t, sc_i18n_string_get(SC_I18N_VP37_CAL_RUN_STARTED));
}

static void ask_confirmation(Vp37CalTab *t, PendingAction action) {
  t->pending = action;
  gtk_label_set_text(GTK_LABEL(t->confirm_label),
                     sc_i18n_string_get(action == PENDING_CLEAR
                                            ? SC_I18N_VP37_CAL_CONFIRM_CLEAR
                                            : SC_I18N_VP37_CAL_CONFIRM_RUN));
  set_message(t, "");
  update_sensitivity(t);
}

static void on_clear_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  ask_confirmation((Vp37CalTab *)user_data, PENDING_CLEAR);
}

static void on_run_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  ask_confirmation((Vp37CalTab *)user_data, PENDING_RUN);
}

static void on_confirm_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Vp37CalTab *t = (Vp37CalTab *)user_data;
  const PendingAction action = t->pending;
  t->pending = PENDING_NONE;
  if (action == PENDING_CLEAR) {
    run_clear(t);
  } else if (action == PENDING_RUN) {
    run_calibration(t);
  } else {
    /* Nothing was asked. */
  }
  update_sensitivity(t);
}

static void on_cancel_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Vp37CalTab *t = (Vp37CalTab *)user_data;
  t->pending = PENDING_NONE;
  update_sensitivity(t);
}

static void on_refresh_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Vp37CalTab *t = (Vp37CalTab *)user_data;
  if (refresh_status(t)) {
    set_message(t, "");
  }
}

/* ── Layout ────────────────────────────────────────────────────────── */

static GtkWidget *left_label(const char *text) {
  GtkWidget *label = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
  gtk_label_set_wrap(GTK_LABEL(label), TRUE);
  return label;
}

static GtkWidget *dim_label(const char *text) {
  GtkWidget *label = left_label(text);
  gtk_widget_add_css_class(label, "dim-label");
  return label;
}

static GtkWidget *centered_message(const char *text) {
  GtkWidget *label = gtk_label_new(text);
  gtk_label_set_wrap(GTK_LABEL(label), TRUE);
  gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
  gtk_widget_set_halign(label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand(label, TRUE);
  gtk_widget_set_vexpand(label, TRUE);
  return label;
}

static GtkWidget *button(ScI18nKey key, GCallback handler, Vp37CalTab *t) {
  GtkWidget *widget = gtk_button_new_with_label(sc_i18n_string_get(key));
  g_signal_connect(widget, "clicked", handler, t);
  return widget;
}

static GtkWidget *build_status_panel(Vp37CalTab *t) {
  GtkWidget *frame = gtk_frame_new(NULL);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_margin_start(box, 8);
  gtk_widget_set_margin_end(box, 8);
  gtk_widget_set_margin_top(box, 8);
  gtk_widget_set_margin_bottom(box, 8);
  gtk_frame_set_child(GTK_FRAME(frame), box);
  t->state_label = left_label("");
  t->result_label = left_label("");
  t->source_label = left_label("");
  t->axis_label = left_label("");
  t->stored_label = left_label("");
  t->reference_label = left_label("");
  gtk_box_append(GTK_BOX(box), t->state_label);
  gtk_box_append(GTK_BOX(box), t->result_label);
  gtk_box_append(GTK_BOX(box), t->source_label);
  gtk_box_append(GTK_BOX(box), t->axis_label);
  gtk_box_append(GTK_BOX(box), t->stored_label);
  gtk_box_append(GTK_BOX(box), t->reference_label);
  gtk_box_append(GTK_BOX(box),
                 dim_label(sc_i18n_string_get(SC_I18N_VP37_CAL_HZ_NOTE)));
  return frame;
}

static GtkWidget *build_confirm_bar(Vp37CalTab *t) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  t->confirm_label = left_label("");
  gtk_widget_set_hexpand(t->confirm_label, TRUE);
  gtk_box_append(GTK_BOX(bar), t->confirm_label);
  GtkWidget *confirm =
      button(SC_I18N_VP37_CAL_BTN_CONFIRM, G_CALLBACK(on_confirm_clicked), t);
  gtk_widget_add_css_class(confirm, "destructive-action");
  gtk_box_append(GTK_BOX(bar), confirm);
  gtk_box_append(GTK_BOX(bar), button(SC_I18N_VP37_CAL_BTN_CANCEL,
                                      G_CALLBACK(on_cancel_clicked), t));
  gtk_widget_set_visible(bar, FALSE);
  return bar;
}

GtkWidget *sc_vp37_cal_tab_build(AppState *state, size_t module_index) {
  Vp37CalTab *t = g_new0(Vp37CalTab, 1);
  t->state = state;
  t->module_index = module_index;

  GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_start(root, 12);
  gtk_widget_set_margin_end(root, 12);
  gtk_widget_set_margin_top(root, 12);
  gtk_widget_set_margin_bottom(root, 12);
  t->root = root;
  g_object_set_data_full(G_OBJECT(root), "sc-vp37-cal-tab", t,
                         vp37_cal_tab_free);

  ScVp37CalStatus status;
  char err[512];
  err[0] = '\0';
  if (!sc_vp37_cal_get_status(&state->core, module_index, &status, err,
                              sizeof(err))) {
    char text[640];
    (void)snprintf(text, sizeof(text),
                   sc_i18n_string_get(SC_I18N_VP37_CAL_LOAD_FAILED_FMT), err);
    gtk_box_append(GTK_BOX(root), centered_message(text));
    return root;
  }
  if (!status.supported) {
    gtk_box_append(GTK_BOX(root),
                   centered_message(sc_i18n_string_get(SC_I18N_VP37_CAL_NONE)));
    return root;
  }

  gtk_box_append(GTK_BOX(root), build_status_panel(t));

  GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  t->clear_button =
      button(SC_I18N_VP37_CAL_BTN_CLEAR, G_CALLBACK(on_clear_clicked), t);
  t->run_button =
      button(SC_I18N_VP37_CAL_BTN_RUN, G_CALLBACK(on_run_clicked), t);
  t->refresh_button =
      button(SC_I18N_VP37_CAL_BTN_REFRESH, G_CALLBACK(on_refresh_clicked), t);
  gtk_box_append(GTK_BOX(controls), t->clear_button);
  gtk_box_append(GTK_BOX(controls), t->run_button);
  gtk_box_append(GTK_BOX(controls), t->refresh_button);
  gtk_box_append(GTK_BOX(root), controls);

  t->confirm_bar = build_confirm_bar(t);
  gtk_box_append(GTK_BOX(root), t->confirm_bar);

  t->message = left_label("");
  gtk_box_append(GTK_BOX(root), t->message);
  gtk_box_append(GTK_BOX(root),
                 dim_label(sc_i18n_string_get(SC_I18N_VP37_CAL_NOTE)));

  render_status(t, &status);
  update_sensitivity(t);
  t->poll_id = g_timeout_add(SC_VP37_CAL_POLL_INTERVAL_MS, on_poll, t);
  return root;
}
