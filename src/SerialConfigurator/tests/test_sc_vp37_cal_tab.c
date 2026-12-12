/*
 * sc_vp37_cal_tab: the VP37 calibration sub-tab of the ECU page, built
 * against the mock ECU. Covers the message for an older firmware, the
 * status in the operator's words, the confirmation before each action, the
 * reset of the saved reference, a forced calibration followed through the
 * silent ECU to its result, and the refusals.
 *
 * Like test_sc_tests_tab.c it needs a display and skips without one; the
 * widgets are never realised. The source is embedded by #include so the
 * test can reach the tab state behind the root widget.
 */

#include "../src/ui/sc_vp37_cal_tab.c"

#include "sc_mock_ecu.h"

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ASSERT(cond, msg)                                                 \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL: %s - %s (line %d)\n", __func__, (msg), __LINE__); \
      return 1;                                                                \
    }                                                                          \
  } while (0)

#define TEST_ASSERT_CONTAINS(label, text, msg)                                 \
  do {                                                                         \
    const char *got_ = gtk_label_get_text(GTK_LABEL(label));                   \
    if (strstr(got_, (text)) == NULL) {                                        \
      fprintf(stderr, "FAIL: %s - %s (line %d): '%s' lacks '%s'\n", __func__,  \
              (msg), __LINE__, got_, (text));                                  \
      return 1;                                                                \
    }                                                                          \
  } while (0)

#define TEST_ASSERT_TEXT(label, text, msg)                                     \
  do {                                                                         \
    const char *got_ = gtk_label_get_text(GTK_LABEL(label));                   \
    if (strcmp(got_, (text)) != 0) {                                           \
      fprintf(stderr, "FAIL: %s - %s (line %d): '%s' is not '%s'\n", __func__, \
              (msg), __LINE__, got_, (text));                                  \
      return 1;                                                                \
    }                                                                          \
  } while (0)

static AppState s_state;

/* Build the tab for the mock ECU; the caller owns the returned root. */
static GtkWidget *build_tab(void) {
  memset(&s_state, 0, sizeof(s_state));
  if (!sc_mock_ecu_detected_core(&s_state.core)) {
    return NULL;
  }
  s_state.connected = true;
  GtkWidget *root = sc_vp37_cal_tab_build(&s_state, sc_mock_ecu_module_index());
  g_object_ref_sink(root);
  return root;
}

static Vp37CalTab *tab_of(GtkWidget *root) {
  return (Vp37CalTab *)g_object_get_data(G_OBJECT(root), "sc-vp37-cal-tab");
}

static bool sensitive(GtkWidget *widget) {
  return gtk_widget_get_sensitive(widget);
}

static int test_older_firmware_gets_a_message(void) {
  sc_mock_ecu_reset();
  s_ecu.vp37_compiled = false;
  GtkWidget *root = build_tab();
  TEST_ASSERT(root != NULL, "built");
  GtkWidget *child = gtk_widget_get_first_child(root);
  TEST_ASSERT(child != NULL && GTK_IS_LABEL(child), "one message label");
  TEST_ASSERT(gtk_widget_get_next_sibling(child) == NULL, "nothing else");
  TEST_ASSERT_TEXT(child, sc_i18n_string_get(SC_I18N_VP37_CAL_NONE), "text");
  TEST_ASSERT(tab_of(root)->poll_id == 0u, "no polling");
  g_object_unref(root);
  return 0;
}

static int test_status_speaks_the_operator_language(void) {
  sc_mock_ecu_reset();
  GtkWidget *root = build_tab();
  TEST_ASSERT(root != NULL, "built");
  Vp37CalTab *t = tab_of(root);
  TEST_ASSERT_CONTAINS(t->state_label,
                       "Calibrated. The actuator drive is ready", "state");
  TEST_ASSERT_CONTAINS(t->result_label, "succeeded (attempt 1)", "result");
  TEST_ASSERT_CONTAINS(t->source_label, "taken from the saved reference",
                       "source");
  TEST_ASSERT_CONTAINS(t->axis_label, "MIN -12 Hz", "bottom below zero");
  TEST_ASSERT_CONTAINS(t->axis_label, "MID 388 Hz", "middle");
  TEST_ASSERT_CONTAINS(t->axis_label, "MAX 789 Hz", "top");
  TEST_ASSERT_TEXT(t->stored_label,
                   sc_i18n_string_get(SC_I18N_VP37_CAL_STORED_YES), "stored");
  TEST_ASSERT_CONTAINS(t->reference_label, "rest -15 Hz, top 786 Hz",
                       "reference");
  TEST_ASSERT_CONTAINS(t->reference_label, "25.4", "fuel temperature");
  TEST_ASSERT(sensitive(t->clear_button) && sensitive(t->run_button),
              "both actions offered");
  TEST_ASSERT(!gtk_widget_get_visible(t->confirm_bar), "no question yet");
  TEST_ASSERT(t->poll_id != 0u, "polling armed");

  /* A stopped pump without a stroke or a saved reference. */
  s_ecu.vp37_status_reply = "SC_OK VP37_CAL state=stopped result=interrupted "
                            "attempts=3 stored=0 source=none";
  TEST_ASSERT(refresh_status(t), "status read");
  TEST_ASSERT_CONTAINS(t->state_label, "actuator drive is off", "stopped");
  TEST_ASSERT_CONTAINS(t->result_label, "stop valve check", "interrupted");
  TEST_ASSERT_TEXT(t->axis_label, "", "no stroke");
  TEST_ASSERT_TEXT(t->reference_label, "", "no reference");
  TEST_ASSERT(!sensitive(t->clear_button), "nothing saved to delete");
  TEST_ASSERT(sensitive(t->run_button), "a forced calibration is offered");

  /* Before the first attempt, and while the ECU calibrates at start-up. */
  s_ecu.vp37_status_reply = MOCK_VP37_CALIBRATING;
  TEST_ASSERT(refresh_status(t), "status read");
  TEST_ASSERT_CONTAINS(t->state_label, "Calibrating", "calibrating");
  TEST_ASSERT_TEXT(t->result_label,
                   sc_i18n_string_get(SC_I18N_VP37_CAL_NO_ATTEMPT),
                   "no attempt");
  TEST_ASSERT(!sensitive(t->clear_button) && !sensitive(t->run_button),
              "no action while it calibrates");

  const guint poll_id = t->poll_id;
  g_object_unref(root);
  TEST_ASSERT(g_main_context_find_source_by_id(NULL, poll_id) == NULL,
              "poll timer goes with the tab");
  return 0;
}

static int test_reset_asks_first_then_deletes_the_reference(void) {
  sc_mock_ecu_reset();
  GtkWidget *root = build_tab();
  TEST_ASSERT(root != NULL, "built");
  Vp37CalTab *t = tab_of(root);

  on_clear_clicked(NULL, t);
  TEST_ASSERT(gtk_widget_get_visible(t->confirm_bar), "question shown");
  TEST_ASSERT_TEXT(t->confirm_label,
                   sc_i18n_string_get(SC_I18N_VP37_CAL_CONFIRM_CLEAR),
                   "what it asks");
  TEST_ASSERT(!sensitive(t->clear_button) && !sensitive(t->run_button),
              "one question at a time");
  TEST_ASSERT(s_ecu.vp37_clears == 0u, "nothing sent before the answer");

  on_cancel_clicked(NULL, t);
  TEST_ASSERT(!gtk_widget_get_visible(t->confirm_bar), "question gone");
  TEST_ASSERT(s_ecu.vp37_clears == 0u && !s_ecu.authenticated,
              "cancel sends nothing");

  on_clear_clicked(NULL, t);
  s_ecu.vp37_status_reply =
      "SC_OK VP37_CAL state=ready result=ok attempts=1 stored=0 "
      "source=reused min=-12 mid=388 max=789 rest=-15 top=786 ft_x10=254";
  on_confirm_clicked(NULL, t);
  TEST_ASSERT(s_ecu.vp37_clears == 1u, "deleted");
  TEST_ASSERT(s_ecu.authenticated, "after authentication");
  TEST_ASSERT(s_ecu.vp37_runs == 0u, "no calibration");
  TEST_ASSERT_TEXT(t->message, sc_i18n_string_get(SC_I18N_VP37_CAL_CLEARED),
                   "confirmed");
  TEST_ASSERT_TEXT(t->stored_label,
                   sc_i18n_string_get(SC_I18N_VP37_CAL_STORED_NO),
                   "the next start measures again");
  TEST_ASSERT_CONTAINS(t->axis_label, "MAX 789 Hz",
                       "the pump keeps its stroke");
  TEST_ASSERT(!sensitive(t->clear_button), "nothing left to delete");
  TEST_ASSERT(!gtk_widget_get_visible(t->confirm_bar), "question gone");
  g_object_unref(root);
  return 0;
}

static int test_forced_run_is_followed_through_the_silent_ecu(void) {
  sc_mock_ecu_reset();
  GtkWidget *root = build_tab();
  TEST_ASSERT(root != NULL, "built");
  Vp37CalTab *t = tab_of(root);

  s_ecu.engine_running = true;
  s_ecu.vp37_drive_active = true;
  on_run_clicked(NULL, t);
  TEST_ASSERT_CONTAINS(t->confirm_label,
                       "close the stop valve to stop a "
                       "running engine",
                       "the operator sees the effect before confirming");
  on_confirm_clicked(NULL, t);
  TEST_ASSERT(s_ecu.vp37_runs == 1u, "run requested");
  TEST_ASSERT(t->following, "followed");
  TEST_ASSERT_TEXT(t->message, sc_i18n_string_get(SC_I18N_VP37_CAL_RUN_STARTED),
                   "started");
  TEST_ASSERT(!sensitive(t->run_button) && !sensitive(t->clear_button) &&
                  !sensitive(t->refresh_button),
              "nothing else while it runs");

  /* The attempt blocks the ECU: a failed read is no error now. */
  s_ecu.vp37_silent_polls = 1u;
  TEST_ASSERT(!refresh_status(t), "silent ECU");
  TEST_ASSERT(t->following, "still followed");
  TEST_ASSERT_TEXT(t->message, sc_i18n_string_get(SC_I18N_VP37_CAL_WAITING),
                   "waiting");

  s_ecu.vp37_calibrating_polls = 1u;
  TEST_ASSERT(refresh_status(t), "calibrating");
  TEST_ASSERT(t->following, "still followed");

  s_ecu.vp37_status_reply =
      "SC_OK VP37_CAL state=ready result=ok attempts=1 stored=1 "
      "source=learned min=3 mid=402 max=801 rest=3 top=801 ft_x10=231";
  TEST_ASSERT(refresh_status(t), "result");
  TEST_ASSERT(!t->following, "settled");
  TEST_ASSERT_TEXT(t->message, "Calibration finished: succeeded.", "done");
  TEST_ASSERT_CONTAINS(t->source_label, "measured from matching sweeps",
                       "new stroke");
  TEST_ASSERT_CONTAINS(t->axis_label, "MAX 801 Hz", "new top");
  TEST_ASSERT(sensitive(t->run_button) && sensitive(t->clear_button) &&
                  sensitive(t->refresh_button),
              "actions back");

  /* A run that gives up leaves the drive off and says why. */
  on_run_clicked(NULL, t);
  on_confirm_clicked(NULL, t);
  s_ecu.vp37_status_reply = "SC_OK VP37_CAL state=stopped result=failed "
                            "attempts=3 stored=1 source=none";
  TEST_ASSERT(refresh_status(t), "result");
  TEST_ASSERT(!t->following, "settled");
  TEST_ASSERT_TEXT(t->message,
                   "Calibration gave up: the sweeps found no consistent "
                   "stroke. The actuator drive stays off.",
                   "gave up");
  TEST_ASSERT(sensitive(t->run_button), "another forced run is offered");

  /* A run that never settles ends at the deadline. */
  on_run_clicked(NULL, t);
  on_confirm_clicked(NULL, t);
  t->follow_started_ms -= SC_VP37_CAL_WAIT_TIMEOUT_MS;
  s_ecu.vp37_silent_polls = 1u;
  TEST_ASSERT(!refresh_status(t), "silent");
  TEST_ASSERT(!t->following, "no longer followed");
  TEST_ASSERT_TEXT(t->message, sc_i18n_string_get(SC_I18N_VP37_CAL_TIMEOUT),
                   "timeout");
  TEST_ASSERT(sensitive(t->refresh_button), "refresh offered again");
  TEST_ASSERT(s_ecu.vp37_runs == 3u, "three runs");
  g_object_unref(root);
  return 0;
}

static int test_refusals_are_explained(void) {
  sc_mock_ecu_reset();
  GtkWidget *root = build_tab();
  TEST_ASSERT(root != NULL, "built");
  Vp37CalTab *t = tab_of(root);

  s_ecu.vp37_drive_active = true;
  on_clear_clicked(NULL, t);
  on_confirm_clicked(NULL, t);
  TEST_ASSERT_CONTAINS(t->message,
                       "the shaft is turning, the actuator drive "
                       "is active, or a calibration or test",
                       "clear explains when the erase is blocked");
  s_ecu.vp37_drive_active = false;

  s_ecu.vp37_busy = true;
  on_run_clicked(NULL, t);
  on_confirm_clicked(NULL, t);
  TEST_ASSERT_TEXT(t->message,
                   "Refused: a calibration or a test is in progress", "busy");
  TEST_ASSERT(!t->following, "nothing to follow");
  s_ecu.vp37_busy = false;

  s_ecu.vp37_storage_fails = true;
  on_clear_clicked(NULL, t);
  on_confirm_clicked(NULL, t);
  TEST_ASSERT_TEXT(t->message, "Refused: the flash write failed", "storage");
  TEST_ASSERT(s_ecu.vp37_runs == 0u && s_ecu.vp37_clears == 0u, "nothing done");
  TEST_ASSERT(sensitive(t->run_button) && sensitive(t->clear_button),
              "both offered again");
  g_object_unref(root);
  return 0;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  const char *display = g_getenv("DISPLAY");
  const char *wayland = g_getenv("WAYLAND_DISPLAY");
  if ((display == NULL || display[0] == '\0') &&
      (wayland == NULL || wayland[0] == '\0')) {
    fprintf(stdout, "test_sc_vp37_cal_tab: skipped "
                    "(no DISPLAY / WAYLAND_DISPLAY in env)\n");
    return SC_TEST_SKIPPED;
  }
  if (!gtk_init_check()) {
    fprintf(stdout, "test_sc_vp37_cal_tab: skipped "
                    "(gtk_init_check failed - no usable display)\n");
    return SC_TEST_SKIPPED;
  }
  /* gtk_init takes the system locale; numbers are checked with a dot. */
  (void)setlocale(LC_NUMERIC, "C");
  sc_i18n_set_locale(SC_LOCALE_EN);

  int failures = 0;
  failures += test_older_firmware_gets_a_message();
  failures += test_status_speaks_the_operator_language();
  failures += test_reset_asks_first_then_deletes_the_reference();
  failures += test_forced_run_is_followed_through_the_silent_ecu();
  failures += test_refusals_are_explained();
  if (failures != 0) {
    fprintf(stderr, "test_sc_vp37_cal_tab: %d test(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  fprintf(stdout, "test_sc_vp37_cal_tab: all tests passed\n");
  return EXIT_SUCCESS;
}
