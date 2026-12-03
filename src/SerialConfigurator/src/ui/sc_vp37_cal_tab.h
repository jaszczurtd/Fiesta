#ifndef SC_VP37_CAL_TAB_H
#define SC_VP37_CAL_TAB_H

/*
 * Values tab of the ECU: the "VP37 calibration" sub-tab.
 *
 * Shows the state of the start-up calibration, the stroke the pump runs
 * with (MIN, MID, MAX), whether flash holds a reference for the next start,
 * and the reference itself. Two buttons act on it after a confirmation:
 * one deletes the saved reference, the other calibrates again now. A
 * firmware without the SC_VP37_CAL_* commands gets a message instead.
 *
 * The panel polls SC_VP37_CAL_STATUS while it is visible. After a forced
 * calibration it treats failed reads as the ECU still calibrating, because
 * the attempt blocks the ECU's replies, until the state settles or
 * SC_VP37_CAL_WAIT_TIMEOUT_MS passes.
 */

#include <gtk/gtk.h>
#include <stddef.h>

#include "sc_ui_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Build the VP37 calibration sub-tab for the module at
 *        @p module_index.
 *
 * Reads the status synchronously. The returned widget owns its state and its
 * poll timer; both go away with the widget on the next rebuild.
 */
GtkWidget *sc_vp37_cal_tab_build(AppState *state, size_t module_index);

#ifdef __cplusplus
}
#endif

#endif /* SC_VP37_CAL_TAB_H */
