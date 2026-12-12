#include "sc_i18n.h"
#include "../config.h"

#include <hal/core/hal_array.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* ── Locale code table ───────────────────────────────────────────────── */

static const char *const k_locale_codes[SC_LOCALE_COUNT] = {
    [SC_LOCALE_EN] = "en",
    [SC_LOCALE_PL] = "pl",
};

/* ── String tables (designated initializers - missing slots are NULL) ── */

static const char *const k_strings_en[SC_I18N_KEY_COUNT] = {
    [SC_I18N_APP_TITLE] = "Fiesta USB Configurator",
    [SC_I18N_TAB_MODULES] = "Modules",
    [SC_I18N_TAB_FLASH] = "Flash",
    [SC_I18N_FRAME_MODULES] = "Modules",

    [SC_I18N_BTN_DETECT] = "Detect Fiesta Modules",
    [SC_I18N_BTN_DISCONNECT] = "Disconnect",
    [SC_I18N_BTN_DETECTING] = "Detecting...",

    [SC_I18N_LOG_IDLE] = "Press \"Detect Fiesta Modules\" to discover "
                         "connected Fiesta modules.\n",
    [SC_I18N_LOG_DETECTING] = "Detection started... please wait.\n",
    [SC_I18N_LOG_DISCONNECTED] =
        "Disconnected. Application state has been reset.\n"
        "Press \"Detect Fiesta Modules\" to start detection again.\n",
    [SC_I18N_LOG_DETECTION_FAILED] = "Detection failed: internal task error.\n",
    [SC_I18N_LOG_AUTO_REFRESH_HEADER] = "\n[INFO] Starting automatic metadata "
                                        "refresh for detected modules...\n",
    [SC_I18N_LOG_AUTO_REFRESH_FOR_FMT] =
        "\n[INFO] Automatic metadata refresh for %s...\n",
    [SC_I18N_LOG_NO_TARGETS] =
        "[INFO] No detected module eligible for metadata refresh.\n",
    [SC_I18N_LOG_WARN_PREFIX] = "[WARN] ",
    [SC_I18N_LOG_CLOSE_PENDING] =
        "[INFO] Closing once detection or flashing finishes.",

    [SC_I18N_PLACEHOLDER_INITIAL] = "Run detection to populate module details.",
    [SC_I18N_PLACEHOLDER_DETECTING] = "Detecting modules...",
    [SC_I18N_PLACEHOLDER_FINISHED] = "Detection + metadata refresh finished.",
    [SC_I18N_PLACEHOLDER_FAILED] = "Detection/metadata workflow failed.",
    [SC_I18N_PLACEHOLDER_SELECT_MODULE] = "Select a module to view details.",
    [SC_I18N_PLACEHOLDER_UNKNOWN_ROW] = "Unknown module row selected.",

    [SC_I18N_LABEL_DETECTED_SUFFIX] = " (detected)",
    [SC_I18N_LABEL_AMBIGUOUS_FMT] = " (x%zu, ambiguous)",

    [SC_I18N_FLASH_PLACEHOLDER] =
        "Detect Fiesta modules first. The flash sections appear here "
        "once at least one module responds to HELLO.",
    [SC_I18N_FLASH_SECTION_HEADER_FMT] = "Flash - %s",
    [SC_I18N_FLASH_LBL_UF2] = "UF2 artifact (auto):",
    [SC_I18N_FLASH_LBL_MANIFEST] = "Manifest:",
    [SC_I18N_FLASH_BTN_PICK_MANIFEST] = "Choose manifest...",
    [SC_I18N_FLASH_BTN_CLEAR_MANIFEST] = "Clear",
    [SC_I18N_FLASH_BTN_FLASH] = "Flash",
    [SC_I18N_FLASH_NO_PATH] = "(none)",
    [SC_I18N_FLASH_DIALOG_MANIFEST_TITLE] = "Select manifest JSON",
    [SC_I18N_FLASH_FILTER_MANIFEST] = "Manifest JSON",
    [SC_I18N_FLASH_STATUS_INITIAL] =
        "Pick a manifest to start. The matching UF2 fills in automatically.",
    [SC_I18N_FLASH_STATUS_UF2_FAIL_FMT] = "UF2 format check failed (%s): %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_OK] =
        "Manifest parsed; sha256 matches; UF2 format OK.",
    [SC_I18N_FLASH_STATUS_MANIFEST_PARSE_FAIL_FMT] =
        "Manifest parse failed: %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_VERIFY_FAIL_FMT] =
        "Manifest verification failed: %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_NEEDS_UF2] =
        "Manifest parsed; add the uf2_file field so the UF2 sidecar can be "
        "resolved.",
    [SC_I18N_FLASH_STATUS_FLASH_TODO] = "Flash flow not implemented yet (Phase "
                                        "6.5). Lock plumbing is exercised.",
    [SC_I18N_FLASH_STATUS_LOCK_RELEASED] =
        "Lock released. Pick paths and click Flash again once Phase 6.5 lands.",
    [SC_I18N_FLASH_STATUS_NEED_DETECTION] =
        "Detect the module before flashing.",
    [SC_I18N_FLASH_STATUS_NEED_UF2] =
        "Pick a manifest with uf2_file before flashing.",
    [SC_I18N_FLASH_STATUS_RUNNING_FMT] = "Flashing: %s",
    [SC_I18N_FLASH_STATUS_COPY_FRACTION_FMT] = "Flashing: COPY (%u%%)",
    [SC_I18N_FLASH_STATUS_DONE_FMT] = "Flash OK: %s",
    [SC_I18N_FLASH_STATUS_FAILED_FMT] = "Flash failed: %s - %s",
    [SC_I18N_FLASH_RESULT_OK] = "OK",
    [SC_I18N_FLASH_RESULT_FAIL] = "FAIL",

    [SC_I18N_STATUS_NO_META] = "No metadata (module not detected).",
    [SC_I18N_STATUS_NO_CATALOG] = "No catalog read (module not detected).",
    [SC_I18N_STATUS_NO_VALUES] = "No values read (module not detected).",
    [SC_I18N_STATUS_NO_PROBE] = "No param probe (module not detected).",
    [SC_I18N_STATUS_WAITING] = "Waiting for detection...",

    [SC_I18N_STATUS_MODULE_UNAVAILABLE] = "Module status unavailable.",
    [SC_I18N_STATUS_NOT_DETECTED] = "Module not detected.",
    [SC_I18N_STATUS_AMBIGUOUS_META] = "Ambiguous target: metadata skipped.",
    [SC_I18N_STATUS_AMBIGUOUS_CATALOG] = "Ambiguous target: catalog skipped.",
    [SC_I18N_STATUS_AMBIGUOUS_VALUES] = "Ambiguous target: values skipped.",
    [SC_I18N_STATUS_AMBIGUOUS_PROBE] =
        "Ambiguous target: param probes skipped.",
    [SC_I18N_STATUS_META_TRANSPORT_ERR] = "SC_GET_META transport error.",
    [SC_I18N_STATUS_PROTOCOL_UNSUPPORTED] =
        "SC protocol not supported by this firmware yet.",
    [SC_I18N_STATUS_PROTOCOL_UNSUPPORTED_SHORT] = "SC protocol not supported.",
    [SC_I18N_STATUS_META_FAILED_FMT] = "SC_GET_META failed: %s",
    [SC_I18N_STATUS_SKIP_META_TRANSPORT] =
        "Skipped: metadata transport failed.",
    [SC_I18N_STATUS_SKIP_META_FAILED] = "Skipped: metadata failed.",
    [SC_I18N_STATUS_META_REFRESHED] = "Metadata refreshed.",
    [SC_I18N_STATUS_CATALOG_TRANSPORT_ERR] =
        "SC_GET_PARAM_LIST transport error.",
    [SC_I18N_STATUS_SKIP_CATALOG_TRANSPORT] =
        "Skipped: catalog transport failed.",
    [SC_I18N_STATUS_CATALOG_PARSE_FAILED] = "Catalog parse failed.",
    [SC_I18N_STATUS_SKIP_CATALOG_PARSE] = "Skipped: catalog parse failed.",
    [SC_I18N_STATUS_CATALOG_READ_FMT] = "Catalog read: %zu id(s)%s",
    [SC_I18N_STATUS_TRUNCATED_SUFFIX] = " (truncated)",
    [SC_I18N_STATUS_VALUES_TRANSPORT_ERR] = "SC_GET_VALUES transport error.",
    [SC_I18N_STATUS_SKIP_VALUES_TRANSPORT] =
        "Skipped: values transport failed.",
    [SC_I18N_STATUS_VALUES_PARSE_FAILED] = "Values parse failed.",
    [SC_I18N_STATUS_SKIP_VALUES_PARSE] = "Skipped: values parse failed.",
    [SC_I18N_STATUS_VALUES_READ_FMT] = "Values read: %zu entry(ies)%s",
    [SC_I18N_STATUS_NO_IDS_TO_PROBE] = "No parameter ids to probe.",
    [SC_I18N_STATUS_PROBE_PARTIAL_FMT] =
        "Probe partial: ok=%zu fail=%zu mismatch=%zu",
    [SC_I18N_STATUS_PROBE_OK_FMT] = "Probe ok: %zu id(s), mismatch=%zu",
    [SC_I18N_STATUS_PROBE_SKIPPED] = "Probe skipped (fast auto-refresh).",

    [SC_I18N_TAB_VALUES] = "Values",
    [SC_I18N_VALUES_PLACEHOLDER] = "Run detection to populate the Values tab.",
    [SC_I18N_VALUES_NO_DETECTED_MODULES] = "No modules detected.",
    [SC_I18N_VALUES_NO_PARAMS] = "No parameters exposed by this module.",
    [SC_I18N_VALUES_LOADING] = "Loading parameters...",
    [SC_I18N_VALUES_LOAD_FAILED_FMT] = "Failed to load %s: %s",
    [SC_I18N_VALUES_BTN_APPLY_STAGED] = "Use",
    [SC_I18N_VALUES_BTN_COMMIT] = "Save",
    [SC_I18N_VALUES_BTN_REVERT] = "Revert",
    [SC_I18N_VALUES_AUTH_FAILED_FMT] = "Authentication failed: %s",
    [SC_I18N_VALUES_APPLY_OK_FMT] = "Applied %u parameter(s) to staging.",
    [SC_I18N_VALUES_APPLY_FAILED_FMT] = "Apply failed for %s: %s",
    [SC_I18N_VALUES_NOTHING_TO_APPLY] =
        "Nothing to apply - no edited parameters.",
    [SC_I18N_VALUES_COMMIT_OK] = "Saved.",
    [SC_I18N_VALUES_COMMIT_FAILED_FMT] = "Save failed: %s",
    [SC_I18N_VALUES_REVERT_OK] = "Reverted.",
    [SC_I18N_VALUES_REVERT_FAILED_FMT] = "Revert failed: %s",
    [SC_I18N_RTC_DATE] = "Date",
    [SC_I18N_RTC_YEARS_FMT] = "Years %d-%d",
    [SC_I18N_RTC_LOCAL_TIME] = "Local time CET/CEST",
    [SC_I18N_RTC_HOUR] = "Hour",
    [SC_I18N_RTC_MINUTE] = "Minute",
    [SC_I18N_RTC_SECOND] = "Second",
    [SC_I18N_RTC_STATE_TRUSTED] = "Clock state: OK",
    [SC_I18N_RTC_STATE_UNTRUSTED] =
        "Clock state: time not trusted - set the date and time",
    [SC_I18N_RTC_STATE_UNKNOWN] = "Clock state: unknown",
    [SC_I18N_RTC_BTN_SET] = "Set date and time",
    [SC_I18N_RTC_BTN_READ] = "Read from device",
    [SC_I18N_RTC_BUSY] = "Wait until detection or flashing finishes.",
    [SC_I18N_RTC_RANGE_FMT] = "%s %d is outside %d-%d.",
    [SC_I18N_RTC_SET_OK] = "Date and time set.",
    [SC_I18N_RTC_SET_FAILED_FMT] = "Setting the date and time failed: %s",
    [SC_I18N_RTC_SET_REVERT_FAILED_FMT] =
        "Setting the date and time failed: %s. Clearing the staged values "
        "also failed: %s",
    [SC_I18N_RTC_SET_READ_FAILED_FMT] =
        "Date and time set, but reading them back failed: %s",
    [SC_I18N_RTC_READ_OK] = "Read from the device.",
    [SC_I18N_RTC_READ_FAILED_FMT] = "Reading the device failed: %s",

    [SC_I18N_MODULE_INACTIVE] = "inactive",
    [SC_I18N_TAB_MAP] = "GPS View",
    [SC_I18N_MAP_PLACEHOLDER] =
        "Connect and detect Clocks to see the GPS position.",
    [SC_I18N_MAP_UNAVAILABLE] =
        "Map view disabled: libshumate not found at build time.",
    [SC_I18N_MAP_WAITING_FIX] = "Waiting for GPS fix...",
    [SC_I18N_MAP_STATUS_FMT] = "Lat %.6f  Lon %.6f  %.1f km/h",
    [SC_I18N_MAP_BTN_RECENTER] = "Recenter",
    [SC_I18N_MAP_DISCONNECTED] = "Disconnected.",
    [SC_I18N_VALUES_SUBTAB_SETTINGS] = "Settings",
    [SC_I18N_VALUES_SUBTAB_TESTS] = "Tests",
    [SC_I18N_TESTS_NONE] = "No tests available",
    [SC_I18N_TESTS_LOAD_FAILED_FMT] = "Failed to load the tests: %s",
    [SC_I18N_TESTS_BTN_RUN_SEQUENCE] = "Run sequence",
    [SC_I18N_TESTS_BTN_RUN] = "Run",
    [SC_I18N_TESTS_BTN_SKIP] = "Skip",
    [SC_I18N_TESTS_BTN_STOP] = "Stop",
    [SC_I18N_TESTS_BTN_DEFAULTS] = "Defaults",
    [SC_I18N_TESTS_SEQUENCE_LIST_FMT] = "Sequence: %s",
    [SC_I18N_TESTS_IN_SEQUENCE] = "Part of the sequence",
    [SC_I18N_TESTS_ON_REQUEST] = "On request only",
    [SC_I18N_TESTS_SHARED_PARAMS] = "All tests",
    [SC_I18N_TESTS_NOTE] = "A test started here stops when the configurator "
                           "loses contact with the module.",
    [SC_I18N_TESTS_IDLE] = "No test running.",
    [SC_I18N_TESTS_RUNNING_FMT] = "Running: %s (%s)",
    [SC_I18N_TESTS_SOURCE_SC] = "started here",
    [SC_I18N_TESTS_SOURCE_CONSOLE] = "started from the console",
    [SC_I18N_TESTS_SEQUENCE_STEP_FMT] = "Sequence: test %u of %u",
    [SC_I18N_TESTS_ELAPSED_FMT] = "Elapsed: %.1f s",
    [SC_I18N_TESTS_DEMAND_FMT] = "Demand: %.1f %%",
    [SC_I18N_TESTS_POSITION_FMT] = "Position: %.1f %%",
    [SC_I18N_TESTS_DRIVE_UNKNOWN] = "Demand and position unavailable",
    [SC_I18N_TESTS_LAST_FMT] = "Last: %s - %s",
    [SC_I18N_TESTS_STARTED_FMT] = "Started: %s",
    [SC_I18N_TESTS_STOP_REQUESTED] = "Stop requested.",
    [SC_I18N_TESTS_SKIP_REQUESTED] = "Skip requested.",
    [SC_I18N_TESTS_REFUSED_FMT] = "Refused: %s",
    [SC_I18N_TESTS_ENGINE_RUNNING] = "the engine is running",
    [SC_I18N_TESTS_BUSY] = "the module is busy, try again",
    [SC_I18N_TESTS_PARAM_FAILED_FMT] = "Parameter %s refused: %s",
    [SC_I18N_TESTS_STATUS_FAILED_FMT] = "Status read failed: %s",
    [SC_I18N_TEST_NAME_CYCLIC] = "Cyclic ramps",
    [SC_I18N_TEST_DESC_CYCLIC] = "0-100-0 % ramps at four speeds, repeated for "
                                 "the given cycles and passes.",
    [SC_I18N_TEST_NAME_RANDOM] = "Random positions",
    [SC_I18N_TEST_DESC_RANDOM] =
        "Random positions, each held for the given time.",
    [SC_I18N_TEST_NAME_TOP] = "Upper staircase",
    [SC_I18N_TEST_DESC_TOP] =
        "Steps 75, 85.5, 88 and 95 %, then 0 %, each held for the dwell.",
    [SC_I18N_TEST_NAME_TOPZERO] = "Upper steps from rest",
    [SC_I18N_TEST_DESC_TOPZERO] =
        "The same thresholds, each approached from 0 %.",
    [SC_I18N_TEST_NAME_POT] = "Pot turn",
    [SC_I18N_TEST_DESC_POT] =
        "A tracked ramp to 100 %, a hold, the ramp back and a rest.",
    [SC_I18N_TEST_NAME_CHARGE] = "Charge lamp",
    [SC_I18N_TEST_DESC_CHARGE] = "The lamp lit, then off, then blinking.",
    [SC_I18N_TEST_NAME_OIL] = "Oil pressure lamp",
    [SC_I18N_TEST_DESC_OIL] = "The lamp lit, then off, then blinking the way "
                              "it does with a faulty sender.",
    [SC_I18N_TEST_NAME_RPM] = "Tachometer",
    [SC_I18N_TEST_DESC_RPM] =
        "The needle at 1000, 3000, 5000 and 7000 rpm, then back at 0.",
    [SC_I18N_TEST_NAME_SPEED] = "Speedometer",
    [SC_I18N_TEST_DESC_SPEED] = "The needle at 20, 60, 100, 140, 180 and "
                                "220 km/h, then back at 0.",
    [SC_I18N_TEST_NAME_BUZZER] = "Buzzer",
    [SC_I18N_TEST_DESC_BUZZER] = "The short, the middle and the long signal.",
    [SC_I18N_TEST_PARAM_PASSES] = "Passes",
    [SC_I18N_TEST_PARAM_CYCLES] = "Cycles per profile",
    [SC_I18N_TEST_PARAM_DURATION] = "Duration",
    [SC_I18N_TEST_PARAM_HOLD] = "Hold per position",
    [SC_I18N_TEST_PARAM_DWELL] = "Dwell per step",
    [SC_I18N_TEST_PARAM_SERIES] = "Series",
    [SC_I18N_TEST_PARAM_RATE] = "Ramp rate",
    [SC_I18N_TEST_PARAM_HOLD_TOP] = "Hold at 100 %",
    [SC_I18N_TEST_PARAM_REST] = "Rest at 0 %",
    [SC_I18N_TEST_PARAM_STEP] = "Time of one step",
    [SC_I18N_TEST_PROGRESS_PROFILE_FMT] = "profile %d",
    [SC_I18N_TEST_PROGRESS_RATE_FMT] = "%d %%/s",
    [SC_I18N_TEST_PROGRESS_CYCLE_FMT] = "cycle %d/%d",
    [SC_I18N_TEST_PROGRESS_PASS_FMT] = "pass %d/%d",
    [SC_I18N_TEST_PROGRESS_TARGET_FMT] = "target %d %%",
    [SC_I18N_TEST_PROGRESS_NEXT_FMT] = "next in %.1f s",
    [SC_I18N_TEST_PROGRESS_LEFT_FMT] = "%d s left",
    [SC_I18N_TEST_PROGRESS_SETPOINT_FMT] = "setpoint %.1f %%",
    [SC_I18N_TEST_PROGRESS_SERIES_FMT] = "series %d/%d",
    [SC_I18N_TEST_PROGRESS_PHASE_FMT] = "phase: %s",
    [SC_I18N_TEST_PROGRESS_STEP_FMT] = "step %d/%d",
    [SC_I18N_TEST_PROGRESS_RPM_FMT] = "%d rpm",
    [SC_I18N_TEST_PROGRESS_SPEED_FMT] = "%d km/h",
    [SC_I18N_TEST_PHASE_RISE] = "rising",
    [SC_I18N_TEST_PHASE_HOLD] = "holding",
    [SC_I18N_TEST_PHASE_FALL] = "falling",
    [SC_I18N_TEST_PHASE_REST] = "resting",
    [SC_I18N_TEST_STEP_LAMP_OFF] = "lamp off",
    [SC_I18N_TEST_STEP_LAMP_LIT] = "lamp lit",
    [SC_I18N_TEST_STEP_LAMP_BLINK] = "lamp blinking",
    [SC_I18N_TEST_STEP_SIGNAL_SHORT] = "short signal",
    [SC_I18N_TEST_STEP_SIGNAL_MIDDLE] = "middle signal",
    [SC_I18N_TEST_STEP_SIGNAL_LONG] = "long signal",
    [SC_I18N_TEST_RESULT_DONE] = "done",
    [SC_I18N_TEST_RESULT_OK] = "OK",
    [SC_I18N_TEST_RESULT_FAILED] = "failed",
    [SC_I18N_TEST_RESULT_STOPPED] = "stopped",
    [SC_I18N_TEST_RESULT_HOST_LOST] =
        "stopped: contact with the configurator lost",
    [SC_I18N_TEST_RESULT_SESSION_END] = "stopped: session ended",
    [SC_I18N_TEST_RESULT_ENGINE_RUNNING] = "stopped: the engine started",
    [SC_I18N_VALUES_SUBTAB_VP37_CAL] = "VP37 calibration",
    [SC_I18N_VP37_CAL_NONE] =
        "This firmware does not report the VP37 calibration",
    [SC_I18N_VP37_CAL_LOAD_FAILED_FMT] = "Failed to read the calibration: %s",
    [SC_I18N_VP37_CAL_STATE_CALIBRATING] =
        "Calibrating: the pump waits for the result",
    [SC_I18N_VP37_CAL_STATE_READY] = "Calibrated. The actuator drive is ready",
    [SC_I18N_VP37_CAL_STATE_STOPPED] =
        "Pump stopped. The actuator drive is off",
    [SC_I18N_VP37_CAL_NO_ATTEMPT] = "Last attempt: none yet",
    [SC_I18N_VP37_CAL_RESULT_FMT] = "Last attempt: %s (attempt %u)",
    [SC_I18N_VP37_CAL_RESULT_OK] = "succeeded",
    [SC_I18N_VP37_CAL_RESULT_ALREADY] = "the pump was calibrated before",
    [SC_I18N_VP37_CAL_RESULT_BASELINE] =
        "the Adjustometer baseline was not ready",
    [SC_I18N_VP37_CAL_RESULT_PID] = "the position controller did not start",
    [SC_I18N_VP37_CAL_RESULT_FAILED] = "the sweeps found no consistent stroke",
    [SC_I18N_VP37_CAL_RESULT_INTERRUPTED] =
        "interrupted by shaft motion at the end of a forced run, a stop "
        "valve check, the drive or a bad reading",
    [SC_I18N_VP37_CAL_RESULT_OUTPUT] = "the actuator outputs are missing",
    [SC_I18N_VP37_CAL_SOURCE_FMT] = "Stroke in use: %s",
    [SC_I18N_VP37_CAL_SOURCE_NONE] = "none",
    [SC_I18N_VP37_CAL_SOURCE_MEASURED] = "measured at this start, not saved",
    [SC_I18N_VP37_CAL_SOURCE_LEARNED] = "measured from matching sweeps",
    [SC_I18N_VP37_CAL_SOURCE_REUSED] = "taken from the saved reference",
    [SC_I18N_VP37_CAL_AXIS_FMT] = "MIN %d Hz    MID %d Hz    MAX %d Hz",
    [SC_I18N_VP37_CAL_STORED_YES] =
        "Flash holds a reference for the next start",
    [SC_I18N_VP37_CAL_STORED_NO] =
        "Flash has no reference. The next start measures the stroke again",
    [SC_I18N_VP37_CAL_REFERENCE_FMT] =
        "Reference of this stroke: rest %d Hz, top %d Hz, fuel %.1f °C",
    [SC_I18N_VP37_CAL_HZ_NOTE] =
        "Positions are Adjustometer frequencies below its baseline.",
    [SC_I18N_VP37_CAL_BTN_CLEAR] = "Reset saved min/mid/max",
    [SC_I18N_VP37_CAL_BTN_RUN] = "Force calibration",
    [SC_I18N_VP37_CAL_BTN_REFRESH] = "Refresh",
    [SC_I18N_VP37_CAL_BTN_CONFIRM] = "Confirm",
    [SC_I18N_VP37_CAL_BTN_CANCEL] = "Cancel",
    [SC_I18N_VP37_CAL_CONFIRM_CLEAR] =
        "Delete the saved reference? The pump keeps its stroke until the next "
        "start, which measures a new one.",
    [SC_I18N_VP37_CAL_CONFIRM_RUN] =
        "Force calibration? The ECU will close the stop valve to stop a "
        "running engine before the first sweep. If the shaft is still "
        "turning afterward, the valve stays closed until the shaft stops "
        "and a repeat succeeds.",
    [SC_I18N_VP37_CAL_CLEARED] = "Saved reference deleted.",
    [SC_I18N_VP37_CAL_RUN_STARTED] =
        "Calibration started, waiting for the ECU...",
    [SC_I18N_VP37_CAL_WAITING] =
        "The ECU is calibrating and does not answer yet...",
    [SC_I18N_VP37_CAL_RUN_DONE_FMT] = "Calibration finished: %s.",
    [SC_I18N_VP37_CAL_RUN_STOPPED_FMT] =
        "Calibration gave up: %s. The actuator drive stays off.",
    [SC_I18N_VP37_CAL_TIMEOUT] =
        "The ECU did not report a finished calibration in time.",
    [SC_I18N_VP37_CAL_BUSY] = "a calibration or a test is in progress",
    [SC_I18N_VP37_CAL_CLEAR_BUSY] =
        "the shaft is turning, the actuator drive is active, or a calibration "
        "or test is in progress",
    [SC_I18N_VP37_CAL_STORAGE_FAILED] = "the flash write failed",
    [SC_I18N_VP37_CAL_NOTE] =
        "Stop the engine and release the pedal before deleting the reference. "
        "The next start measures a new stroke. Forced calibration cuts fuel "
        "throughout the sweeps. If the shaft continues to turn, the ECU waits "
        "for 500 ms without a Hall edge before repeating the measurement. "
        "If calibration gives up, the drive stays off.",
};

/*
 * Polish translations. Protocol tokens (SC_GET_*, HELLO) are kept verbatim
 * because they are wire identifiers, not natural-language text. Format
 * specifiers stay in the same positions so the C-side caller does not need
 * to know which locale is active.
 */
static const char *const k_strings_pl[SC_I18N_KEY_COUNT] = {
    [SC_I18N_APP_TITLE] = "Fiesta USB Configurator",
    [SC_I18N_TAB_MODULES] = "Moduły",
    [SC_I18N_TAB_FLASH] = "Flashowanie",
    [SC_I18N_FRAME_MODULES] = "Moduły",

    [SC_I18N_BTN_DETECT] = "Wykryj moduły Fiesta",
    [SC_I18N_BTN_DISCONNECT] = "Rozłącz",
    [SC_I18N_BTN_DETECTING] = "Wykrywanie...",

    [SC_I18N_LOG_IDLE] =
        "Naciśnij \"Wykryj moduły Fiesta\", aby wykryć podłączone moduły.\n",
    [SC_I18N_LOG_DETECTING] = "Wykrywanie rozpoczęte... proszę czekać.\n",
    [SC_I18N_LOG_DISCONNECTED] =
        "Rozłączono. Stan aplikacji został zresetowany.\n"
        "Naciśnij \"Wykryj moduły Fiesta\", aby ponownie uruchomić "
        "wykrywanie.\n",
    [SC_I18N_LOG_DETECTION_FAILED] =
        "Wykrywanie nie powiodło się: wewnętrzny błąd zadania.\n",
    [SC_I18N_LOG_AUTO_REFRESH_HEADER] =
        "\n[INFO] Rozpoczynam automatyczne odświeżanie metadanych dla "
        "wykrytych modułów...\n",
    [SC_I18N_LOG_AUTO_REFRESH_FOR_FMT] =
        "\n[INFO] Automatyczne odświeżenie metadanych dla %s...\n",
    [SC_I18N_LOG_NO_TARGETS] = "[INFO] Brak wykrytych modułów kwalifikujących "
                               "się do odświeżenia metadanych.\n",
    [SC_I18N_LOG_WARN_PREFIX] = "[WARN] ",
    [SC_I18N_LOG_CLOSE_PENDING] =
        "[INFO] Zamknięcie po zakończeniu wykrywania lub wgrywania.",

    [SC_I18N_PLACEHOLDER_INITIAL] =
        "Uruchom wykrywanie, aby wypełnić szczegóły modułu.",
    [SC_I18N_PLACEHOLDER_DETECTING] = "Wykrywanie modułów...",
    [SC_I18N_PLACEHOLDER_FINISHED] =
        "Wykrywanie i odświeżanie metadanych zakończone.",
    [SC_I18N_PLACEHOLDER_FAILED] =
        "Wykrywanie/odświeżanie metadanych nie powiodło się.",
    [SC_I18N_PLACEHOLDER_SELECT_MODULE] =
        "Wybierz moduł, aby zobaczyć szczegóły.",
    [SC_I18N_PLACEHOLDER_UNKNOWN_ROW] = "Wybrano nieznany wiersz modułu.",

    [SC_I18N_LABEL_DETECTED_SUFFIX] = " (wykryty)",
    [SC_I18N_LABEL_AMBIGUOUS_FMT] = " (x%zu, niejednoznaczny)",

    [SC_I18N_FLASH_PLACEHOLDER] =
        "Najpierw wykryj moduły Fiesta. Sekcje flashowania pojawią się tutaj, "
        "gdy przynajmniej jeden moduł odpowie na HELLO.",
    [SC_I18N_FLASH_SECTION_HEADER_FMT] = "Flashowanie - %s",
    [SC_I18N_FLASH_LBL_UF2] = "Plik UF2 (auto):",
    [SC_I18N_FLASH_LBL_MANIFEST] = "Manifest:",
    [SC_I18N_FLASH_BTN_PICK_MANIFEST] = "Wybierz manifest...",
    [SC_I18N_FLASH_BTN_CLEAR_MANIFEST] = "Wyczyść",
    [SC_I18N_FLASH_BTN_FLASH] = "Flashuj",
    [SC_I18N_FLASH_NO_PATH] = "(brak)",
    [SC_I18N_FLASH_DIALOG_MANIFEST_TITLE] = "Wybierz manifest JSON",
    [SC_I18N_FLASH_FILTER_MANIFEST] = "Manifest JSON",
    [SC_I18N_FLASH_STATUS_INITIAL] =
        "Wybierz manifest, aby rozpocząć. Pasujący plik UF2 wypełni się "
        "automatycznie.",
    [SC_I18N_FLASH_STATUS_UF2_FAIL_FMT] =
        "Niepowodzenie sprawdzania formatu UF2 (%s): %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_OK] =
        "Manifest sparsowany; sha256 zgadza się; format UF2 OK.",
    [SC_I18N_FLASH_STATUS_MANIFEST_PARSE_FAIL_FMT] =
        "Niepowodzenie parsowania manifestu: %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_VERIFY_FAIL_FMT] =
        "Niepowodzenie weryfikacji manifestu: %s",
    [SC_I18N_FLASH_STATUS_MANIFEST_NEEDS_UF2] =
        "Manifest sparsowany; dodaj pole uf2_file, aby rozwiązać sąsiadujący "
        "plik UF2.",
    [SC_I18N_FLASH_STATUS_FLASH_TODO] =
        "Przepływ flashowania jeszcze niezaimplementowany (Faza 6.5). "
        "Mechanizm blokady działa.",
    [SC_I18N_FLASH_STATUS_LOCK_RELEASED] =
        "Blokada zwolniona. Wybierz ścieżki i kliknij Flashuj ponownie, "
        "gdy Faza 6.5 będzie gotowa.",
    [SC_I18N_FLASH_STATUS_NEED_DETECTION] =
        "Wykryj moduł zanim zaczniesz flashowanie.",
    [SC_I18N_FLASH_STATUS_NEED_UF2] =
        "Wybierz manifest z polem uf2_file przed flashowaniem.",
    [SC_I18N_FLASH_STATUS_RUNNING_FMT] = "Flashowanie: %s",
    [SC_I18N_FLASH_STATUS_COPY_FRACTION_FMT] = "Flashowanie: COPY (%u%%)",
    [SC_I18N_FLASH_STATUS_DONE_FMT] = "Flash OK: %s",
    [SC_I18N_FLASH_STATUS_FAILED_FMT] = "Flashowanie nieudane: %s - %s",
    [SC_I18N_FLASH_RESULT_OK] = "OK",
    [SC_I18N_FLASH_RESULT_FAIL] = "BŁĄD",

    [SC_I18N_STATUS_NO_META] = "Brak metadanych (moduł niewykryty).",
    [SC_I18N_STATUS_NO_CATALOG] = "Brak odczytu katalogu (moduł niewykryty).",
    [SC_I18N_STATUS_NO_VALUES] = "Brak odczytu wartości (moduł niewykryty).",
    [SC_I18N_STATUS_NO_PROBE] = "Brak sondy parametrów (moduł niewykryty).",
    [SC_I18N_STATUS_WAITING] = "Oczekiwanie na wykrywanie...",

    [SC_I18N_STATUS_MODULE_UNAVAILABLE] = "Status modułu niedostępny.",
    [SC_I18N_STATUS_NOT_DETECTED] = "Moduł niewykryty.",
    [SC_I18N_STATUS_AMBIGUOUS_META] =
        "Niejednoznaczny cel: metadane pominięte.",
    [SC_I18N_STATUS_AMBIGUOUS_CATALOG] =
        "Niejednoznaczny cel: katalog pominięty.",
    [SC_I18N_STATUS_AMBIGUOUS_VALUES] =
        "Niejednoznaczny cel: wartości pominięte.",
    [SC_I18N_STATUS_AMBIGUOUS_PROBE] =
        "Niejednoznaczny cel: sondy parametrów pominięte.",
    [SC_I18N_STATUS_META_TRANSPORT_ERR] = "Błąd transportu SC_GET_META.",
    [SC_I18N_STATUS_PROTOCOL_UNSUPPORTED] =
        "Protokół SC nie jest jeszcze obsługiwany przez to firmware.",
    [SC_I18N_STATUS_PROTOCOL_UNSUPPORTED_SHORT] = "Protokół SC nieobsługiwany.",
    [SC_I18N_STATUS_META_FAILED_FMT] = "SC_GET_META nieudane: %s",
    [SC_I18N_STATUS_SKIP_META_TRANSPORT] =
        "Pominięto: błąd transportu metadanych.",
    [SC_I18N_STATUS_SKIP_META_FAILED] = "Pominięto: metadane nieudane.",
    [SC_I18N_STATUS_META_REFRESHED] = "Metadane odświeżone.",
    [SC_I18N_STATUS_CATALOG_TRANSPORT_ERR] =
        "Błąd transportu SC_GET_PARAM_LIST.",
    [SC_I18N_STATUS_SKIP_CATALOG_TRANSPORT] =
        "Pominięto: błąd transportu katalogu.",
    [SC_I18N_STATUS_CATALOG_PARSE_FAILED] =
        "Niepowodzenie parsowania katalogu.",
    [SC_I18N_STATUS_SKIP_CATALOG_PARSE] =
        "Pominięto: niepowodzenie parsowania katalogu.",
    [SC_I18N_STATUS_CATALOG_READ_FMT] =
        "Katalog wczytany: %zu identyfikator(ów)%s",
    [SC_I18N_STATUS_TRUNCATED_SUFFIX] = " (przycięty)",
    [SC_I18N_STATUS_VALUES_TRANSPORT_ERR] = "Błąd transportu SC_GET_VALUES.",
    [SC_I18N_STATUS_SKIP_VALUES_TRANSPORT] =
        "Pominięto: błąd transportu wartości.",
    [SC_I18N_STATUS_VALUES_PARSE_FAILED] = "Niepowodzenie parsowania wartości.",
    [SC_I18N_STATUS_SKIP_VALUES_PARSE] =
        "Pominięto: niepowodzenie parsowania wartości.",
    [SC_I18N_STATUS_VALUES_READ_FMT] = "Wartości wczytane: %zu wpis(ów)%s",
    [SC_I18N_STATUS_NO_IDS_TO_PROBE] =
        "Brak identyfikatorów parametrów do sondowania.",
    [SC_I18N_STATUS_PROBE_PARTIAL_FMT] =
        "Sonda częściowa: ok=%zu blad=%zu niezgodnosc=%zu",
    [SC_I18N_STATUS_PROBE_OK_FMT] = "Sonda ok: %zu id, niezgodnosc=%zu",
    [SC_I18N_STATUS_PROBE_SKIPPED] =
        "Sonda pominięta (szybkie auto-odświeżanie).",

    [SC_I18N_TAB_VALUES] = "Wartości",
    [SC_I18N_VALUES_PLACEHOLDER] =
        "Uruchom detekcję, aby wypełnić zakładkę Wartości.",
    [SC_I18N_VALUES_NO_DETECTED_MODULES] = "Nie wykryto żadnego modułu.",
    [SC_I18N_VALUES_NO_PARAMS] = "Moduł nie udostępnia żadnych parametrów.",
    [SC_I18N_VALUES_LOADING] = "Wczytywanie parametrów...",
    [SC_I18N_VALUES_LOAD_FAILED_FMT] = "Nie udało się wczytać %s: %s",
    [SC_I18N_VALUES_BTN_APPLY_STAGED] = "Użyj",
    [SC_I18N_VALUES_BTN_COMMIT] = "Zapisz",
    [SC_I18N_VALUES_BTN_REVERT] = "Cofnij",
    [SC_I18N_VALUES_AUTH_FAILED_FMT] = "Uwierzytelnianie nie powiodło się: %s",
    [SC_I18N_VALUES_APPLY_OK_FMT] =
        "Zastosowano %u parametr(ów) w buforze staging.",
    [SC_I18N_VALUES_APPLY_FAILED_FMT] = "Nie udało się zastosować %s: %s",
    [SC_I18N_VALUES_NOTHING_TO_APPLY] = "Brak zmian do zastosowania.",
    [SC_I18N_VALUES_COMMIT_OK] = "Zapisano.",
    [SC_I18N_VALUES_COMMIT_FAILED_FMT] = "Zapis nie powiódł się: %s",
    [SC_I18N_VALUES_REVERT_OK] = "Cofnięto.",
    [SC_I18N_VALUES_REVERT_FAILED_FMT] = "Cofnięcie nie powiodło się: %s",
    [SC_I18N_RTC_DATE] = "Data",
    [SC_I18N_RTC_YEARS_FMT] = "Lata %d-%d",
    [SC_I18N_RTC_LOCAL_TIME] = "Czas lokalny CET/CEST",
    [SC_I18N_RTC_HOUR] = "Godzina",
    [SC_I18N_RTC_MINUTE] = "Minuta",
    [SC_I18N_RTC_SECOND] = "Sekunda",
    [SC_I18N_RTC_STATE_TRUSTED] = "Stan zegara: OK",
    [SC_I18N_RTC_STATE_UNTRUSTED] =
        "Stan zegara: czas niepewny - ustaw datę i godzinę",
    [SC_I18N_RTC_STATE_UNKNOWN] = "Stan zegara: nieznany",
    [SC_I18N_RTC_BTN_SET] = "Ustaw datę i godzinę",
    [SC_I18N_RTC_BTN_READ] = "Odczytaj z urządzenia",
    [SC_I18N_RTC_BUSY] = "Zaczekaj na koniec wykrywania lub wgrywania.",
    [SC_I18N_RTC_RANGE_FMT] = "%s %d leży poza zakresem %d-%d.",
    [SC_I18N_RTC_SET_OK] = "Ustawiono datę i godzinę.",
    [SC_I18N_RTC_SET_FAILED_FMT] =
        "Ustawienie daty i godziny nie powiodło się: %s",
    [SC_I18N_RTC_SET_REVERT_FAILED_FMT] =
        "Ustawienie daty i godziny nie powiodło się: %s. Wycofanie wartości "
        "z bufora staging też się nie powiodło: %s",
    [SC_I18N_RTC_SET_READ_FAILED_FMT] =
        "Ustawiono datę i godzinę, ale ponowny odczyt nie powiódł się: %s",
    [SC_I18N_RTC_READ_OK] = "Odczytano z urządzenia.",
    [SC_I18N_RTC_READ_FAILED_FMT] = "Odczyt z urządzenia nie powiódł się: %s",

    [SC_I18N_MODULE_INACTIVE] = "nieaktywny",
    [SC_I18N_TAB_MAP] = "Widok GPS",
    [SC_I18N_MAP_PLACEHOLDER] =
        "Podłącz i wykryj Clocks, aby zobaczyć pozycję GPS.",
    [SC_I18N_MAP_UNAVAILABLE] =
        "Widok mapy wyłączony: brak biblioteki libshumate w czasie budowania.",
    [SC_I18N_MAP_WAITING_FIX] = "Oczekiwanie na ustalenie pozycji GPS...",
    [SC_I18N_MAP_STATUS_FMT] = "Sz. %.6f  Dł. %.6f  %.1f km/h",
    [SC_I18N_MAP_BTN_RECENTER] = "Wyśrodkuj",
    [SC_I18N_MAP_DISCONNECTED] = "Rozłączono.",
    [SC_I18N_VALUES_SUBTAB_SETTINGS] = "Ustawienia",
    [SC_I18N_VALUES_SUBTAB_TESTS] = "Testy",
    [SC_I18N_TESTS_NONE] = "Brak dostępnych testów",
    [SC_I18N_TESTS_LOAD_FAILED_FMT] = "Nie udało się wczytać testów: %s",
    [SC_I18N_TESTS_BTN_RUN_SEQUENCE] = "Uruchom sekwencję",
    [SC_I18N_TESTS_BTN_RUN] = "Uruchom",
    [SC_I18N_TESTS_BTN_SKIP] = "Pomiń",
    [SC_I18N_TESTS_BTN_STOP] = "Zatrzymaj",
    [SC_I18N_TESTS_BTN_DEFAULTS] = "Domyślne",
    [SC_I18N_TESTS_SEQUENCE_LIST_FMT] = "Sekwencja: %s",
    [SC_I18N_TESTS_IN_SEQUENCE] = "Część sekwencji",
    [SC_I18N_TESTS_ON_REQUEST] = "Tylko na żądanie",
    [SC_I18N_TESTS_SHARED_PARAMS] = "Wszystkie testy",
    [SC_I18N_TESTS_NOTE] = "Test uruchomiony stąd zatrzymuje się, gdy "
                           "konfigurator traci kontakt z modułem.",
    [SC_I18N_TESTS_IDLE] = "Żaden test nie jest wykonywany.",
    [SC_I18N_TESTS_RUNNING_FMT] = "Wykonywany: %s (%s)",
    [SC_I18N_TESTS_SOURCE_SC] = "uruchomiony stąd",
    [SC_I18N_TESTS_SOURCE_CONSOLE] = "uruchomiony z konsoli",
    [SC_I18N_TESTS_SEQUENCE_STEP_FMT] = "Sekwencja: test %u z %u",
    [SC_I18N_TESTS_ELAPSED_FMT] = "Czas: %.1f s",
    [SC_I18N_TESTS_DEMAND_FMT] = "Zadane: %.1f %%",
    [SC_I18N_TESTS_POSITION_FMT] = "Położenie: %.1f %%",
    [SC_I18N_TESTS_DRIVE_UNKNOWN] = "Zadane i położenie niedostępne",
    [SC_I18N_TESTS_LAST_FMT] = "Ostatni: %s - %s",
    [SC_I18N_TESTS_STARTED_FMT] = "Uruchomiono: %s",
    [SC_I18N_TESTS_STOP_REQUESTED] = "Zażądano zatrzymania.",
    [SC_I18N_TESTS_SKIP_REQUESTED] = "Zażądano pominięcia.",
    [SC_I18N_TESTS_REFUSED_FMT] = "Odmowa: %s",
    [SC_I18N_TESTS_ENGINE_RUNNING] = "silnik pracuje",
    [SC_I18N_TESTS_BUSY] = "moduł jest zajęty, spróbuj ponownie",
    [SC_I18N_TESTS_PARAM_FAILED_FMT] = "Parametr %s odrzucony: %s",
    [SC_I18N_TESTS_STATUS_FAILED_FMT] = "Odczyt stanu nie powiódł się: %s",
    [SC_I18N_TEST_NAME_CYCLIC] = "Rampy cykliczne",
    [SC_I18N_TEST_DESC_CYCLIC] = "Rampy 0-100-0 % z czterema prędkościami, "
                                 "powtarzane zadaną liczbę cykli i przebiegów.",
    [SC_I18N_TEST_NAME_RANDOM] = "Losowe położenia",
    [SC_I18N_TEST_DESC_RANDOM] =
        "Losowe położenia, każde utrzymywane przez zadany czas.",
    [SC_I18N_TEST_NAME_TOP] = "Schody górne",
    [SC_I18N_TEST_DESC_TOP] = "Stopnie 75, 85,5, 88 i 95 %, potem 0 %, każdy "
                              "utrzymywany przez czas postoju.",
    [SC_I18N_TEST_NAME_TOPZERO] = "Górne progi od zera",
    [SC_I18N_TEST_DESC_TOPZERO] = "Te same progi, każdy osiągany od 0 %.",
    [SC_I18N_TEST_NAME_POT] = "Obrót potencjometru",
    [SC_I18N_TEST_DESC_POT] =
        "Śledzona rampa do 100 %, postój, rampa w dół i spoczynek.",
    [SC_I18N_TEST_NAME_CHARGE] = "Kontrolka ładowania",
    [SC_I18N_TEST_DESC_CHARGE] = "Kontrolka świeci, gaśnie, a potem miga.",
    [SC_I18N_TEST_NAME_OIL] = "Kontrolka ciśnienia oleju",
    [SC_I18N_TEST_DESC_OIL] = "Kontrolka świeci, gaśnie, a potem miga tak "
                              "jak przy uszkodzonym czujniku.",
    [SC_I18N_TEST_NAME_RPM] = "Obrotomierz",
    [SC_I18N_TEST_DESC_RPM] = "Wskazówka na 1000, 3000, 5000 i 7000 obr/min, "
                              "na końcu z powrotem na 0.",
    [SC_I18N_TEST_NAME_SPEED] = "Prędkościomierz",
    [SC_I18N_TEST_DESC_SPEED] = "Wskazówka na 20, 60, 100, 140, 180 "
                                "i 220 km/h, na końcu z powrotem na 0.",
    [SC_I18N_TEST_NAME_BUZZER] = "Buzzer",
    [SC_I18N_TEST_DESC_BUZZER] = "Sygnał krótki, średni i długi.",
    [SC_I18N_TEST_PARAM_PASSES] = "Przebiegi",
    [SC_I18N_TEST_PARAM_CYCLES] = "Cykle na profil",
    [SC_I18N_TEST_PARAM_DURATION] = "Czas trwania",
    [SC_I18N_TEST_PARAM_HOLD] = "Postój w położeniu",
    [SC_I18N_TEST_PARAM_DWELL] = "Postój na stopniu",
    [SC_I18N_TEST_PARAM_SERIES] = "Serie",
    [SC_I18N_TEST_PARAM_RATE] = "Prędkość rampy",
    [SC_I18N_TEST_PARAM_HOLD_TOP] = "Postój na 100 %",
    [SC_I18N_TEST_PARAM_REST] = "Spoczynek na 0 %",
    [SC_I18N_TEST_PARAM_STEP] = "Czas jednego kroku",
    [SC_I18N_TEST_PROGRESS_PROFILE_FMT] = "profil %d",
    [SC_I18N_TEST_PROGRESS_RATE_FMT] = "%d %%/s",
    [SC_I18N_TEST_PROGRESS_CYCLE_FMT] = "cykl %d/%d",
    [SC_I18N_TEST_PROGRESS_PASS_FMT] = "przebieg %d/%d",
    [SC_I18N_TEST_PROGRESS_TARGET_FMT] = "cel %d %%",
    [SC_I18N_TEST_PROGRESS_NEXT_FMT] = "następny za %.1f s",
    [SC_I18N_TEST_PROGRESS_LEFT_FMT] = "pozostało %d s",
    [SC_I18N_TEST_PROGRESS_SETPOINT_FMT] = "nastawa %.1f %%",
    [SC_I18N_TEST_PROGRESS_SERIES_FMT] = "seria %d/%d",
    [SC_I18N_TEST_PROGRESS_PHASE_FMT] = "faza: %s",
    [SC_I18N_TEST_PROGRESS_STEP_FMT] = "krok %d/%d",
    [SC_I18N_TEST_PROGRESS_RPM_FMT] = "%d obr/min",
    [SC_I18N_TEST_PROGRESS_SPEED_FMT] = "%d km/h",
    [SC_I18N_TEST_PHASE_RISE] = "narastanie",
    [SC_I18N_TEST_PHASE_HOLD] = "postój",
    [SC_I18N_TEST_PHASE_FALL] = "opadanie",
    [SC_I18N_TEST_PHASE_REST] = "spoczynek",
    [SC_I18N_TEST_STEP_LAMP_OFF] = "kontrolka zgaszona",
    [SC_I18N_TEST_STEP_LAMP_LIT] = "kontrolka świeci",
    [SC_I18N_TEST_STEP_LAMP_BLINK] = "kontrolka miga",
    [SC_I18N_TEST_STEP_SIGNAL_SHORT] = "sygnał krótki",
    [SC_I18N_TEST_STEP_SIGNAL_MIDDLE] = "sygnał średni",
    [SC_I18N_TEST_STEP_SIGNAL_LONG] = "sygnał długi",
    [SC_I18N_TEST_RESULT_DONE] = "zakończony",
    [SC_I18N_TEST_RESULT_OK] = "OK",
    [SC_I18N_TEST_RESULT_FAILED] = "błąd",
    [SC_I18N_TEST_RESULT_STOPPED] = "zatrzymany",
    [SC_I18N_TEST_RESULT_HOST_LOST] =
        "zatrzymany: utracono kontakt z konfiguratorem",
    [SC_I18N_TEST_RESULT_SESSION_END] = "zatrzymany: koniec sesji",
    [SC_I18N_TEST_RESULT_ENGINE_RUNNING] = "zatrzymany: silnik uruchomiony",
    [SC_I18N_VALUES_SUBTAB_VP37_CAL] = "Kalibracja VP37",
    [SC_I18N_VP37_CAL_NONE] = "Ten firmware nie podaje stanu kalibracji VP37",
    [SC_I18N_VP37_CAL_LOAD_FAILED_FMT] =
        "Odczyt kalibracji nie powiódł się: %s",
    [SC_I18N_VP37_CAL_STATE_CALIBRATING] =
        "Kalibracja w toku: pompa czeka na wynik",
    [SC_I18N_VP37_CAL_STATE_READY] =
        "Kalibracja zakończona. Napęd nastawnika jest gotowy",
    [SC_I18N_VP37_CAL_STATE_STOPPED] =
        "Pompa zatrzymana. Napęd nastawnika jest wyłączony",
    [SC_I18N_VP37_CAL_NO_ATTEMPT] = "Ostatnia próba: jeszcze żadnej",
    [SC_I18N_VP37_CAL_RESULT_FMT] = "Ostatnia próba: %s (próba %u)",
    [SC_I18N_VP37_CAL_RESULT_OK] = "udana",
    [SC_I18N_VP37_CAL_RESULT_ALREADY] = "pompa była już skalibrowana",
    [SC_I18N_VP37_CAL_RESULT_BASELINE] =
        "baseline Adjustometera nie był gotowy",
    [SC_I18N_VP37_CAL_RESULT_PID] = "regulator położenia nie wystartował",
    [SC_I18N_VP37_CAL_RESULT_FAILED] = "przejazdy nie dały zgodnego skoku",
    [SC_I18N_VP37_CAL_RESULT_INTERRUPTED] =
        "przerwana przez obroty na końcu wymuszonej próby, kontrolę "
        "zaworu stop, napęd albo błędny odczyt",
    [SC_I18N_VP37_CAL_RESULT_OUTPUT] = "brak wyjść nastawnika",
    [SC_I18N_VP37_CAL_SOURCE_FMT] = "Skok w użyciu: %s",
    [SC_I18N_VP37_CAL_SOURCE_NONE] = "brak",
    [SC_I18N_VP37_CAL_SOURCE_MEASURED] =
        "zmierzony przy tym starcie, bez zapisu",
    [SC_I18N_VP37_CAL_SOURCE_LEARNED] = "zmierzony w zgodnych przejazdach",
    [SC_I18N_VP37_CAL_SOURCE_REUSED] = "wzięty z zapisanej referencji",
    [SC_I18N_VP37_CAL_AXIS_FMT] = "MIN %d Hz    MID %d Hz    MAX %d Hz",
    [SC_I18N_VP37_CAL_STORED_YES] =
        "Flash zawiera referencję na następny start",
    [SC_I18N_VP37_CAL_STORED_NO] =
        "Brak referencji we flashu. Następny start zmierzy skok od nowa",
    [SC_I18N_VP37_CAL_REFERENCE_FMT] =
        "Referencja tego skoku: spoczynek %d Hz, góra %d Hz, paliwo %.1f °C",
    [SC_I18N_VP37_CAL_HZ_NOTE] =
        "Położenia to częstotliwości Adjustometera poniżej jego baseline.",
    [SC_I18N_VP37_CAL_BTN_CLEAR] = "Kasuj zapisane min/mid/max",
    [SC_I18N_VP37_CAL_BTN_RUN] = "Wymuś kalibrację",
    [SC_I18N_VP37_CAL_BTN_REFRESH] = "Odśwież",
    [SC_I18N_VP37_CAL_BTN_CONFIRM] = "Potwierdź",
    [SC_I18N_VP37_CAL_BTN_CANCEL] = "Anuluj",
    [SC_I18N_VP37_CAL_CONFIRM_CLEAR] =
        "Usunąć zapisaną referencję? Pompa zachowa skok do następnego startu, "
        "który zmierzy nowy.",
    [SC_I18N_VP37_CAL_CONFIRM_RUN] =
        "Wymusić kalibrację? Przed pierwszym przejazdem ECU zamknie zawór "
        "stop, żeby zgasić pracujący silnik. Jeśli po pomiarze wał nadal "
        "się obraca, zawór pozostanie zamknięty do zatrzymania wału i "
        "udanej kolejnej próby.",
    [SC_I18N_VP37_CAL_CLEARED] = "Zapisana referencja usunięta.",
    [SC_I18N_VP37_CAL_RUN_STARTED] = "Kalibracja rozpoczęta, czekam na ECU...",
    [SC_I18N_VP37_CAL_WAITING] = "ECU kalibruje i jeszcze nie odpowiada...",
    [SC_I18N_VP37_CAL_RUN_DONE_FMT] = "Kalibracja zakończona: %s.",
    [SC_I18N_VP37_CAL_RUN_STOPPED_FMT] =
        "Kalibracja się poddała: %s. Napęd nastawnika pozostaje wyłączony.",
    [SC_I18N_VP37_CAL_TIMEOUT] =
        "ECU nie zgłosiło końca kalibracji w oczekiwanym czasie.",
    [SC_I18N_VP37_CAL_BUSY] = "trwa kalibracja albo test",
    [SC_I18N_VP37_CAL_CLEAR_BUSY] =
        "wał się obraca, napęd nastawnika jest aktywny albo trwa kalibracja "
        "lub test",
    [SC_I18N_VP37_CAL_STORAGE_FAILED] = "zapis flash się nie udał",
    [SC_I18N_VP37_CAL_NOTE] =
        "Przed skasowaniem referencji zgaś silnik i zwolnij pedał. Następny "
        "start zmierzy nowy skok. Wymuszona kalibracja odcina paliwo na czas "
        "przejazdów. Jeśli wał wciąż się obraca, ECU czeka na 500 ms bez "
        "zbocza z czujnika Halla przed powtórzeniem pomiaru. Po wyczerpaniu "
        "prób napęd pozostaje wyłączony.",
};

static const char *const *const k_locale_tables[SC_LOCALE_COUNT] = {
    [SC_LOCALE_EN] = k_strings_en,
    [SC_LOCALE_PL] = k_strings_pl,
};

/* ── Active locale state ─────────────────────────────────────────────── */

static ScLocale s_locale = SC_LOCALE_EN;
static bool s_locale_initialized = false;

static const char *k_missing = "??";

/* ── Locale resolution ───────────────────────────────────────────────── */

ScLocale sc_i18n_parse_locale_string(const char *s) {
  if (s == NULL || s[0] == '\0' || s[1] == '\0') {
    return SC_LOCALE_EN;
  }
  for (int i = 0; i < SC_LOCALE_COUNT; ++i) {
    const char *code = k_locale_codes[i];
    if (code != NULL && code[0] == s[0] && code[1] == s[1]) {
      return (ScLocale)i;
    }
  }
  return SC_LOCALE_EN;
}

static ScLocale resolve_locale_from_env(void) {
  /* SC_LOCALE wins - explicit override for tests / power users. */
  const char *override = getenv("SC_LOCALE");
  if (override != NULL && override[0] != '\0') {
    return sc_i18n_parse_locale_string(override);
  }

  /* POSIX-flavour env vars - same semantics on Linux and on
   * Windows when launched from MSYS2 or after `setlocale("")`. */
  static const char *const k_lang_vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
  for (size_t i = 0; i < COUNTOF(k_lang_vars); ++i) {
    const char *v = getenv(k_lang_vars[i]);
    if (v != NULL && v[0] != '\0') {
      return sc_i18n_parse_locale_string(v);
    }
  }

  return SC_LOCALE_EN;
}

static void ensure_initialized(void) {
  if (s_locale_initialized) {
    return;
  }
  s_locale = resolve_locale_from_env();
  s_locale_initialized = true;
}

/* ── Public API ──────────────────────────────────────────────────────── */

ScLocale sc_i18n_active_locale(void) {
  ensure_initialized();
  return s_locale;
}

void sc_i18n_set_locale(ScLocale locale) {
  if ((int)locale < 0 || (int)locale >= SC_LOCALE_COUNT) {
    locale = SC_LOCALE_EN;
  }
  s_locale = locale;
  s_locale_initialized = true;
}

const char *sc_i18n_locale_code(ScLocale locale) {
  if ((int)locale < 0 || (int)locale >= SC_LOCALE_COUNT) {
    return k_locale_codes[SC_LOCALE_EN];
  }
  return k_locale_codes[locale];
}

const char *sc_i18n_missing_marker(void) { return k_missing; }

const char *sc_i18n_string_get(ScI18nKey key) {
  ensure_initialized();
  if ((int)key < 0 || (int)key >= SC_I18N_KEY_COUNT) {
    return k_missing;
  }
  const char *const *table = k_locale_tables[s_locale];
  if (table == NULL || table[key] == NULL) {
    /* Fall back to English if the active locale has a gap. This
     * keeps the UI usable when a translator forgets a key, rather
     * than rendering "??" everywhere. */
    const char *const *fallback = k_locale_tables[SC_LOCALE_EN];
    if (fallback != NULL && fallback[key] != NULL) {
      return fallback[key];
    }
    return k_missing;
  }
  return table[key];
}
