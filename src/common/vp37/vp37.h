#ifndef T_VP37
#define T_VP37

#include <JaszczurHAL.h>
#include <hal/control/hal_pid_controller.h>
#include <hal/debug/hal_debug_events.h>
#include <hal/serial/hal_serial.h>

#include "../adjustometer_protocol.h"
#include "vp37_adjustometer.h"
#include "vp37_config.h"
#include "vp37_current.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Value of the position limit getters for NULL and an uncalibrated
 * pump. Positions are signed, so no ordinary value can mark "none"; this one
 * lies far outside any Adjustometer displacement.
 */
#define VP37_POSITION_NONE INT32_MIN

/**
 * @brief Units of the calibrated stroke [stroke units].
 *
 * The controller, its settings and every position interface work on this
 * axis: 0 at the rest stop and VP37_STROKE_UNITS at the top the calibration
 * found. The reading of the Adjustometer, on the sensor's own scale, is turned
 * into it as it arrives (VP37Feedback::sensorPosition to
 * VP37Feedback::position), so a pump with another sensor scale keeps the same
 * settings. The value matches the stroke the earlier settings were tuned on,
 * about 8190 sensor units, so they carried over unchanged.
 */
#define VP37_STROKE_UNITS 8192

typedef enum {
  VP37_CAL_SOURCE_NONE = 0,
  VP37_CAL_SOURCE_MEASURED,
  VP37_CAL_SOURCE_LEARNED,
  VP37_CAL_SOURCE_REUSED
} VP37CalibrationSource;

typedef enum {
  VP37_CAL_PHASE_MIN = 0,
  VP37_CAL_PHASE_MAX,
  VP37_CAL_PHASE_START,
  VP37_CAL_PHASE_RETURN,
  VP37_CAL_PHASE_PROBE
} VP37CalibrationPhase;

/** @brief Adjustometer position feedback and the calibrated range.
 *
 * Two scales meet here. The sensor scale is what the Adjustometer reports:
 * its baseline minus its filtered value, rising as the actuator lifts and
 * signed around an arbitrary zero. The calibration measures the ends of the
 * stroke on it. Everything after that works in stroke units
 * (VP37_STROKE_UNITS): position, adjustMin and adjustMax. */
typedef struct {
  /* Narrow fields first and together: the snapshot copies this struct four
   * times in the bench image, so padding costs RAM. */
  bool calibrationDone;
  bool positionValid;      /**< position holds a reading: one came without
                              signal loss or a pending baseline. */
  bool calibrationFtValid; /**< Every reading of both calibration windows had a
                              working fuel sensor. */
  bool fresh; /**< A new sample arrived since the previous cycle. */
  int16_t calibrationFtDeciC; /**< Reference fuel temperature [0.1 C]: mean of
                                 the readings of the accepted MIN and MAX
                                 windows. */
  uint16_t ageUs;             /**< Age of the newest sample when the
                                 adjustometer published it. */
  int32_t position; /**< Newest quantity position [stroke units]; 0 without a
                       calibrated stroke. */
  int32_t sensorPosition; /**< The same reading on the sensor scale. */
  int32_t calibratedMin;  /**< Installed bottom of the stroke [sensor units]. */
  int32_t calibratedMax;  /**< Installed top of the stroke [sensor units]. */
  VP37CalibrationSource calibrationSource;
  int32_t referenceRestHz;     /**< Reference resting frequency [Hz]. */
  int32_t referenceTopHz;      /**< Reference top frequency [Hz]. */
  int16_t referenceFtDeciC;    /**< Temperature of those frequencies [0.1 C]. */
  bool calibrationInterrupted; /**< The last guarded calibration stopped on
                                  its permission check or an invalid reading,
                                  before its windows could qualify an axis. */
  int32_t adjustMin;           /**< Bottom of the stroke [stroke units]: 0. */
  int32_t adjustMax;           /**< Top of the stroke [stroke units]:
                                  VP37_STROKE_UNITS once calibrated, 0 before. */
  uint32_t commLostSince;  /**< hal_millis() when the adjustometer went quiet,
                              0 while it answers. */
  uint32_t acceptedUs;     /**< hal_micros() at the end of the last read that
                              returned a frame; the communication cutoff runs
                              from it. */
  bool acceptedValid;      /**< acceptedUs holds a read. */
  uint8_t lastStatus;      /**< Status byte of the last adjustometer frame. */
  uint8_t retries;         /**< Retries the last adjustometer read needed. */
  bool commFailed;         /**< Adjustometer silent for longer than allowed. */
  uint32_t rawHz;          /**< Unfiltered position sample. */
  uint32_t filteredHz;     /**< Adjustometer-filtered position sample. */
  uint32_t sampleNumber;   /**< Sequence number of the newest sample. */
  uint32_t sampleUs;       /**< Adjustometer time stamp of the newest sample. */
  hal_status_t readStatus; /**< Result of the last adjustometer read. */
  uint32_t readUs;         /**< Duration of the last adjustometer read. */
  float fuelTempC;         /**< Fuel temperature from the last good frame. */
  float supplyVolts;       /**< Supply measured by the Adjustometer, for
                                diagnostics only [V]. */
  uint32_t readCount;      /**< Good frames since start, wrapping; the board
                                publishes temperature and supply when it
                                changes. */
  uint32_t fuelTempFaultSinceMs; /**< hal_millis() of the first good frame of
                                    the present run of fuel sensor faults;
                                    valid while the newest frame reports one. */
  bool fuelTempFaultRun; /**< The newest good frame reported a fuel sensor
                              fault. VP37_init() leaves it, so a run goes on
                              across a restart of the pump. */
} VP37Feedback;

/** @brief Source-independent requested position and its shared motion ramp. */
typedef struct {
  float requestedPercent; /**< Requested position in 0..100%; -1 before a
                             demand. */
  float
      physicalLimitPercent; /**< Share of the travel that 100 % demand
                               reaches; VP37_PHYSICAL_LIMIT_PERCENT at start,
                               always one VP37_physicalLimitValid() accepts. */
  float topArrivalDecel;    /**< Brake of every rising ramp into the top of
                               the range [% of travel/s^2]; 0 = off. */
  int32_t target;           /**< Position target [stroke units]; meaningful once
                               targetValid. */
  int32_t desired;          /**< Ramped target sent to the PID [stroke units];
                               meaningful once desiredValid. */
  float desiredPosition;    /**< Fractional ramp state [stroke units]. */
  uint32_t targetChangedMs;
  bool targetMoving; /**< The last target change came within
                        VP37_TARGET_STABLE_MS of the one before it. */
  bool atRest;       /**< Zero demand after slew: PWM off, PID state cleared. */
  bool targetValid;  /**< A demand has been accepted since start. */
  bool desiredValid; /**< The ramp has a position to start from. */
} VP37Demand;

/** @brief Holding command from the map, the motion terms and the learned
 * trim. */
typedef struct {
  float pwm;
  float riseBlend;       /**< Filtered upward slew, normalized to the FF
                                       reference rate. */
  float motion;          /**< Additional nominal PWM for upward motion. */
  float motionBoostUp;   /**< Upward motion correction at the reference rate,
                            nominal PWM; scales the map's motion column. */
  float motionBoostDown; /**< Downward motion correction at the reference
                            rate, nominal PWM, subtracted while the target
                            falls. */
  float fallBlend;       /**< Filtered downward rate, reference units. */
  float motionRateCap;   /**< Ramp rate the upward assist saturates at
                            [% of travel/s]; 0 = the full slew. */
  float mapTrim[VP37_MAP_TRIM_KNOTS]; /**< Learned holding-map residual per
                                         position knot, nominal PWM. */
  float mapTrimApplied;      /**< Trim added to the feedforward this step. */
  bool mapTrimEnabled;       /**< Learning and application switch. */
  uint32_t mapTrimTransfers; /**< Integral-to-trim transfers so far. */
  float releaseTrim[VP37_MAP_TRIM_KNOTS]; /**< Holding correction kept across
                                             the release at rest, per position
                                             knot, nominal PWM. */
  float releaseTrimApplied;     /**< Release trim added to the feedforward this
                                   step, nominal PWM. */
  float releaseTrimHoldPercent; /**< Demand of the last settled hold [% of
                                   stroke]. */
  float releaseTrimHoldPwm;     /**< Release trim plus integral at that hold,
                                   nominal PWM. */
  float releaseTrimSettledS;    /**< Time the present target has been settled
                                   [s]. */
  bool releaseTrimHoldValid;    /**< A settled hold waits to be learned, at its
                                   end once the trim has moved into the
                                   integral, otherwise at the release. */
  uint32_t releaseTrimCommits;  /**< Holds committed into the trim so far. */
  /** The end of the approach asks the next step to move the trim into the
   * integral. */
  bool releaseTrimHandoverPending;
  bool releaseTrimHandedOver; /**< The end of the approach from rest, the
                                 first settled hold or a target that does not
                                 stand, moved the trim into the integral; the
                                 trim follows the position again only after
                                 the next rest or a reset of the correction. */
  float releaseTrimRemainder; /**< Part of that trim the integral did not
                                 take, added unchanged until rest, nominal
                                 PWM. */
} VP37Feedforward;

/** @brief Descent assistance runs once for each new position demand. */
typedef enum {
  VP37_DESCENT_UNWIND_WAITING = 0, /**< Await a measured descent. */
  VP37_DESCENT_UNWIND_ACTIVE,      /**< Return part of the acquired bias. */
  VP37_DESCENT_UNWIND_ARRIVED      /**< Keep ordinary I after first arrival. */
} VP37DescentUnwindPhase;

/** @brief The correction loop: gains, authority, dead zone and the settled
 * hold. */
typedef struct {
  hal_pid_controller_t controller;
  int32_t error; /**< Position error the controller last saw, in Hz. */
  float correction;
  float positiveLimit;
  float tf;
  bool saturatedHigh;
  hal_pid_terms_t terms;
  bool integralHold; /**< Settled-position hysteresis currently freezes I. */
  bool integralHoldEnterPending;
  uint32_t integralHoldEnterStartedMs;
  uint32_t integralHoldConfirmMs; /**< Continuous time inside the entry band. */
  bool integralHoldReleasePending;
  uint32_t integralHoldReleaseStartedMs;
  float integralHoldMeanError;   /**< Error low-passed while the target stays
                                      settled, in Hz; noise around the target
                                      averages out, a standing offset does not.
                                    */
  uint32_t integralHoldOffsetMs; /**< Time the mean error must stay outside the
                                      entry band to release the hold; zero
                                      leaves only the large-error release. */
  bool integralHoldOffsetPending;
  uint32_t integralHoldOffsetStartedMs;
  float integralHoldMeanEnterHz; /**< Mean error the hold engages within where
                                      the offset release applies, in Hz. */
  float negativeLimit;
  float upperLimit;
  float kp;
  float ki;
  float kd;
  float topKd;       /**< Additional settled-target D gain [PWM*s/Hz], blended
                          from zero at 85% to its full value at 90% demand. */
  float effectiveKd; /**< Base plus scheduled D gain last sent to the PID,
                          in PWM*s/Hz. */
  bool researchSlowDamping;   /**< Additional low-band velocity damping, off by
                                 default. */
  bool researchRampDamping;   /**< Keep upper measurement D during the reference
                                  ramp in the full-range profile; default off. */
  bool researchRampBraking;   /**< Allow I to brake a plant leading its moving
                                   reference in the full profile; default off. */
  bool researchUpperDeadband; /**< Allow a tuned I dead zone above90% in the
                                  full-range profile; default off. */
  bool slowDampingReady;      /**< Velocity has a preceding feedback sample. */
  int32_t slowDampingPosition;  /**< Previous raw feedback, Hz. */
  float slowDampingVelocity[2]; /**< Cascaded velocity filters, Hz/s. */
  float
      researchReferenceWeight; /**< Upper reference P weight, 0..1; default1. */
  float integralInput; /**< HAL I input: position error and reference increment,
                          Hz. */
  float referenceKp;   /**< Local complete reference gain, PWM/Hz. */
  float slowDampingOutput; /**< Extra nominal PWM correction. */
  float topDBlend; /**< Filtered upper-target damping activation, 0..1. */
  bool
      upperHoldingActive; /**< Stationary upper target qualifies for holding. */
  bool upperHoldingCaptureReady; /**< Upper-stroke capture delay elapsed. */
  float upperHoldingElapsed;     /**< Continuous qualified upper hold [s]. */
  float upperHoldingExtraKp; /**< Additional measured-position gain [PWM/Hz]. */
  float upperHoldingMean;    /**< Mean of the latest holding window [Hz]. */
  float upperHoldingVariance;    /**< Holding window variance [Hz squared]. */
  float upperHoldingBiasElapsed; /**< Time since the last quiet holding update
                                  * [s].
                                  */
  float integralLimit; /**< Available integral contribution in nominal PWM
                             counts. */
  bool
      fullRangePrototype; /**< Research: base I rules across the full stroke. */
  uint8_t researchFreezeMask; /**< Diagnostic: bit0 holds I, bit1 holds the
                                  drive estimate and applied thermal scale. */
  bool
      researchMotionIntegralGate; /**< Conditional I experiment, default off. */
  bool researchDescentIntegralUnwind; /**< Unwind new descent bias during
                                          measured approach; default off. */
  float descentIntegralRetainedShare; /**< Acquired I share retained after
                                          breakaway,0.25..0.75; default0.4. */
  int32_t motionIntegralTarget; /**< Demand whose preceding bias was saved. */
  float motionIntegralBias;     /**< Integral PWM before that demand changed. */
  float
      motionIntegralAnchor; /**< Previous holding I inside the stroke; zero
                                after a maximum demand or at calibration max. */
  int32_t motionIntegralStartPosition; /**< Feedback at the new demand [Hz]. */
  float descentUnwindTarget; /**< Partial return target, in integral PWM. */
  VP37DescentUnwindPhase descentUnwindPhase; /**< Assistance lifecycle. */
  int32_t holdingIntegralTarget; /**< Qualified interior demand [Hz]. */
  float holdingIntegralBias; /**< Measured holding correction [nominal PWM]. */
  float holdingIntegralCandidate; /**< I at the start of qualification [PWM]. */
  float holdingIntegralElapsed;   /**< Continuous qualification time [s]. */
  bool holdingIntegralReady; /**< A stable interior correction was observed. */
  bool descentUnwindUsesHolding; /**< Return target uses measured holding I. */
  bool motionIntegralReady;
  bool motionIntegralHold;        /**< I held by the measured-motion policy. */
  int32_t motionIntegralPosition; /**< Previous measured feedback, Hz. */
  float motionIntegralVelocity;   /**< Filtered measured velocity, Hz/s. */
  bool septemberReference;        /**< Research port selected only at rest. */
  float integralOverride;         /**< Bench cap in nominal PWM; zero selects
                                        position profile. */
  float integralDeadbandTopHz;    /**< Dead zone at full stroke; zero keeps the
                                     base dead zone everywhere. */
  float integralDeadbandHz;       /**< Dead zone applied in the last step. */
  bool integralHoldEntered; /**< Hold engaged in this step; transfer once. */
  bool softFloorActive;
} VP37Pid;

/** @name Supply plausibility faults
 * Bits of VP37Supply::faults and VP37Status::supplyFaults. The ECU divider
 * measures the power stage rail and alone scales the command; the Adjustometer
 * measures it behind the diode that feeds its board, so it reads less by the
 * diode drop. Each bit names the reading the other one contradicts. They only
 * report: none of them changes the drive.
 * @{ */
/** The ECU reading is outside its 5..17 V range while the Adjustometer
 * reports a valid rail. */
#define VP37_SUPPLY_FAULT_LOCAL (1U << 0)
/** The ECU reading is above 17 V and the Adjustometer reads above
 * ADJ_VOLTAGE_MAX_TV: the rail itself is too high. An Adjustometer reading
 * below its range confirms nothing. */
#define VP37_SUPPLY_FAULT_OVERVOLTAGE (1U << 1)
/** The Adjustometer flags its reading outside ADJ_VOLTAGE_MIN_TV..
 * ADJ_VOLTAGE_MAX_TV while the ECU sees the rail between ADJ_VOLTAGE_MIN_TV and
 * VP37_MAX_EXPECTED_SUPPLY_VOLTAGE and more than VP37_SUPPLY_COMPARE_MARGIN_TV
 * away from that reading. */
#define VP37_SUPPLY_FAULT_ADJUSTOMETER (1U << 2)
/** Number of supply fault bits; bit i is (1U << i). */
#define VP37_SUPPLY_FAULT_COUNT 3U
/** All supply fault bits. */
#define VP37_SUPPLY_FAULT_MASK                                                 \
  (VP37_SUPPLY_FAULT_LOCAL | VP37_SUPPLY_FAULT_OVERVOLTAGE |                   \
   VP37_SUPPLY_FAULT_ADJUSTOMETER)
/** @} */

/** @brief Supply-voltage multiplier and the sources it is fused from. */
typedef struct {
  bool cycleEnabled; /**< Full-period supply mean from the shunt
                               capture scales the command; the local ADC
                               snapshot is the fallback. Bench switch V0/V1. */
  bool cycleUsed;
  bool cycleValid;
  float cycleVolts;
  uint32_t cycleUs; /**< Midpoint of the latest supply window [hal_micros]. */
  uint32_t cycleAgeUs; /**< Window age when used by the control step [us]. */
  uint32_t predictionSampleUs; /**< Last supply window consumed by the slope. */
  float predictionSampleVolts; /**< Calibrated mean of that window [V]. */
  float voltageSlope; /**< Filtered slope of fresh supply means [V/s]. */
  float
      predictionVolts; /**< Bounded lead added only to the voltage scale [V]. */
  bool predictionReady; /**< A previous supply window is available. */
  float correction;
  float inputVolts; /**< ECU reading before prediction [V]. */
  float heldVolts;  /**< Predicted or fallback-filtered voltage used by PWM. */
  bool ready;       /**< Compensation voltage has been initialized. */
  bool frozen;      /**< Bench V2: hold the scale, open the supply loop. */
  float localVolts; /**< Unfiltered local ECU ADC voltage. */
  bool overRange;   /**< Local reading above the normal range. */
  uint8_t faults;   /**< VP37_SUPPLY_FAULT_* bits of the latest comparison. */
  uint32_t faultSinceMs[VP37_SUPPLY_FAULT_COUNT]; /**< hal_millis() of the
                       first comparison of the present run of each fault bit;
                       valid while the bit is set. */
  uint8_t faultRuns; /**< Fault bits the latest comparison reported. Unlike
                          @c faults, VP37_init() leaves them, so a run goes on
                          across a restart of the pump. */
} VP37Supply;

/** @brief Thermal multiplier: the fuel-temperature model, the measured drive
 * resistance, the handover between them and the current observation that
 * feeds it. */
typedef struct {
  bool observationEnabled; /**< Scan publish switch (bench Q0/Q1). */
  bool cycleValid;         /**< Healthy capture matched to a latched command. */
  bool cycleSettled;  /**< The matched command was settled before capture. */
  float cycleAmps;    /**< ON-phase mean of the captured PWM period. */
  float cycleVolts;   /**< Supply that belongs to that same capture. */
  int32_t cyclePwm;   /**< Duty reconstructed between actual PWM latches. */
  int32_t cycleDrive; /**< Historical command matched to the PWM latch. */
  uint32_t cycleUs;
  float lastFuelTemp;
  float temperatureCorrection; /**< Filtered multiplier of the complete FF + PID
                                  command. */
  float temperatureCompensationWeight; /**< Bench blend: 0 disables, 1 applies
                                          the model. */
  bool temperatureReady; /**< A valid temperature has initialized the
                            multiplier. */
  float driveResistance; /**< Filtered drive-path resistance from the
                            measured current, in ohms. */
  float
      driveObservationOhms; /**< Last valid matched ratio, including motion. */
  bool driveLearning;       /**< This step accepted a resistance observation. */
  uint32_t
      driveLearnedSamples; /**< Accepted updates, wrapping at UINT32_MAX. */
  float driveCorrection;   /**< Measured replacement for the fuel-temperature
                              multiplier; unity until enough samples. */
  uint32_t driveSamples;   /**< Accepted resistance observations. */
  uint32_t driveUpdatedMs; /**< Last observation that updated resistance. */
  uint32_t
      driveObservedMs;         /**< Last healthy new observation, for expiry;
                                  includes observations paused by a supply change. */
  uint32_t driveFirstSampleMs; /**< First observation of the current estimate;
                                  the filter needs time from here, not just
                                  a count. */
  uint32_t
      driveLastCycleUs; /**< Last consumed current observation timestamp. */
  bool driveCycleSeen;  /**< Timestamp zero is valid at timer wrap. */
  float driveVoltageReference; /**< Supply anchor for detecting a transition. */
  uint32_t driveVoltageChangedMs; /**< Last change of the supply anchor. */
  bool driveVoltageReady;         /**< Supply anchor has been initialized. */
  bool
      driveVoltageSettled; /**< Resistance learning may use the current rail. */
  bool driveResistanceReady; /**< Enough observations to drive the output. */
  bool driveCompensationEnabled; /**< Bench switch for the measured path. */
  bool driveCompensationUsed;    /**< Measured path scaled the last command. */
  float scale;                   /**< Rate-limited multiplier actually applied,
                                           between the measured path and the model. */
  bool scaleReady;               /**< The multiplier has taken a first value. */
  /** After an arrival in the base dead zone the multiplier does not fall
   * until the target moves (bench X7). */
  bool scaleHoldEnabled;
  bool scaleHeld;       /**< The hold shaped the multiplier this step. */
  float scaleHeldBase;  /**< Multiplier when the hold began. */
  float scaleHeldFloor; /**< Lowest source value since the hold began. */
  /** The current loop's target keeps the held excess over the source (bench
   * X9). */
  bool scaleHoldCurrent;
  /** The position has reached the settled target since it settled. */
  bool scaleArrived;
} VP37Thermal;

/** @brief Shunt scan bookkeeping and the newest reduced block. */
typedef struct {
  VP37CurrentPulseResult cycleResult; /**< Newest reduced scan block, kept for
                                         the core-0 `VP37 IPULSE` report. */
  hal_status_t cycleResultStatus;
  uint32_t cycleResultSequence; /**< Increments once per reduced block. */
  uint32_t
      collectUs; /**< Time spent collecting and reducing the latest block. */
  uint32_t reducedUs;    /**< MCU time when the latest reduction completed. */
  uint32_t lastSequence; /**< Scan block sequence last retained. */
  uint32_t blocks;       /**< Blocks retained since start. */
  uint32_t gaps;         /**< Blocks the control loop never saw. */
  uint32_t frameNs;      /**< Frame period reported by the scan. */
  float zeroCounts;      /**< Shunt zero in effect after the latest
                              reduction [ADC code, with its fraction]. */
  uint32_t zeroLearns;   /**< Shunt-zero updates learned at rest. */
  bool running;
} VP37Scan;

/** @brief One command before its application at the next PWM wrap. */
typedef struct {
  uint32_t writtenUs; /**< Local timestamp immediately before the PWM write. */
  float nominalPwm;   /**< FF+position PID, excluding current correction. */
  int32_t pwm; /**< Delivered duty including every correction and clamp. */
  bool driveSettled; /**< Quiet command, position and rail before this write. */
} VP37CurrentCommand;

/** @brief Bounded ON-current feedback and the command history it observes. */
typedef struct {
  VP37CurrentCommand history[VP37_CURRENT_CONTROL_HISTORY];
  VP37CurrentCommand
      matchedCommand; /**< Copy shared by this step's consumers. */
  uint32_t
      matchedSampleSequence; /**< Reduced-block sequence of the cached match. */
  bool
      matchCached; /**< No command was written since this match was resolved. */
  bool matchFound; /**< The cached observation matched one history command. */
  uint32_t count;
  uint32_t next;
  uint32_t lastCycleUs; /**< Last accepted rising edge; zero is valid. */
  uint32_t sampleAgeUs; /**< ON midpoint age when the control step used it. */
  float targetAmps; /**< Newest nominal position command in ON-current units. */
  float sampleTargetAmps; /**< Target belonging to the measured PWM period. */
  float measuredAmps;     /**< Guarded ON-phase mean [A]. */
  float errorAmps;        /**< Historical target minus measured current [A]. */
  float requestedPwm;     /**< Bounded proportional correction before slew. */
  float correctionPwm;    /**< Applied correction in nominal PWM counts. */
  bool enabled; /**< Bench C0/C1; normal control uses the same path. */
  bool active;  /**< A fresh observation matches a recorded command. */
  bool seen;    /**< At least one matching PWM period has been consumed. */
  uint32_t driveStableSinceUs; /**< Start of the present quiet window [us]. */
  uint32_t driveLastCommandUs; /**< Previous write, for continuity checks. */
  int32_t drivePositionReference; /**< Position anchor of the quiet window. */
  int32_t drivePwmReference; /**< Delivered-PWM anchor of the quiet window. */
  bool driveTracking; /**< The quiet-window anchors have been initialized. */
  bool driveSettled; /**< Latest command passed the resistance-learning gate. */
} VP37CurrentControl;

/** @brief The command as written to the actuator. */
typedef struct {
  float pwmValue;
  int32_t lastPWMval;
  int32_t finalPWM;
  bool pwmLimited;
} VP37Output;

/**
 * @brief Board services the VP37 module drives the pump through.
 *
 * Set once per pump with VP37_setCallbacks() before VP37_init(). Start-up and
 * calibration call them on the core that runs VP37_init(), the control step on
 * the core that runs VP37_process(), the bench telemetry adjustometerTransfer
 * on the core that prints it; none of them may wait for the other core.
 */
typedef struct {
  /** Write the quantity actuator command, 0..VP37_PWM_RESOLUTION. */
  void (*writeQuantityPwm)(int32_t command);
  /** Write the timing actuator command, 0..VP37_PWM_RESOLUTION. */
  void (*writeTimingPwm)(int32_t command);
  /** Open or close the pump's stop valve (N109-like fuel cut-off): true
   * lets the pump deliver fuel, false cuts it off. */
  void (*setStopValveOpen)(bool open);
  /** Read the stop valve output back; true while it is commanded open. */
  bool (*stopValveOpen)(void);
  /** Write the register address @p reg to the Adjustometer and read @p len
   * bytes back in one bus transaction; HAL_OK or the bus error. */
  hal_status_t (*adjustometerTransfer)(uint8_t reg, uint8_t *data, size_t len);
  /** Optional: whether the drive may run this step; NULL always allows it. */
  bool (*driveAllowed)(void);
  /** Optional: feed the watchdog during the blocking start-up waits. */
  void (*feedWatchdog)(void);
  /** Optional, telemetry: name of the running bench test, NULL for none. */
  const char *(*activeTestName)(void);
  /** Optional, telemetry: step delay of the running cyclic test [ms]. */
  uint32_t (*cyclicDelayMs)(void);
} VP37Callbacks;

/** @brief What each published status word holds: run, sensor-valid,
 * sensor-fault and supply-fault flags, the good-frame count, and the bit
 * patterns of the two floats. */
enum {
  VP37_STATUS_WORD_FLAGS = 0,
  VP37_STATUS_WORD_READ_COUNT,
  VP37_STATUS_WORD_FUEL_TEMP,
  VP37_STATUS_WORD_SUPPLY,
  VP37_STATUS_WORD_POSITION,
  VP37_STATUS_WORD_POSITION_MIN,
  VP37_STATUS_WORD_POSITION_MAX,
  VP37_STATUS_WORD_FUEL_TEMP_FAULT_SINCE,
  VP37_STATUS_WORD_SUPPLY_FAULT_SINCE, /* one word per supply fault bit */
  VP37_STATUS_WORDS =
      VP37_STATUS_WORD_SUPPLY_FAULT_SINCE + (int)VP37_SUPPLY_FAULT_COUNT
};

/** @brief What every build reads of a pump from another core. */
typedef struct {
  bool initialized;     /**< The pump runs; false again after a stop. */
  bool fuelTempValid;   /**< Successful feedback with a valid fuel sensor. */
  bool fuelTempFault;   /**< The newest good frame reported a sensor fault. */
  uint8_t supplyFaults; /**< VP37_SUPPLY_FAULT_* bits of the latest supply
                             comparison; held while the pump is stopped. */
  uint32_t readCount;   /**< Good Adjustometer frames so far. */
  float fuelTempC;      /**< Fuel temperature of the newest good frame [C]. */
  float supplyVolts;    /**< Adjustometer supply of the newest good frame,
                             for diagnostics only [V]. */
  uint32_t fuelTempFaultSinceMs; /**< hal_millis() when the present run of
                                    fuelTempFault began; valid while it is
                                    set. */
  uint32_t supplyFaultSinceMs[VP37_SUPPLY_FAULT_COUNT]; /**< hal_millis() when
                             the present run of supply fault bit i began, as
                             the control core counted it over every
                             comparison; valid while the bit is set. */
} VP37Status;

/** @brief Phase lock of the control grid to the latch of the quantity PWM. */
typedef struct {
  int32_t trimQ16;        /**< Learned period correction [us / 65536 per
                               step]; kept while no latch is measured. */
  int32_t residualQ16;    /**< Part of the correction not applied yet. */
  int32_t errorUs;        /**< Latest lead error, measured minus wanted [us]. */
  uint32_t sequence;      /**< Scan block the lock used last. */
  uint32_t writeOffsetUs; /**< Step start to PWM write of the latest driven
                               step [us]; zero before the first one. */
  uint32_t readOffsetUs;  /**< Step start to the start of the position read of
                               the step in progress [us]. */
  uint32_t processScaled; /**< Smoothed time from the position read to the PWM
                               write of driven steps, times
                               VP37_LATCH_LOCK_PROCESS_DIVISOR [us]; zero
                               before the first one. */
  uint32_t wantedLeadUs;  /**< Lead of the write before the latch the latest
                               step aimed at [us]. */
} VP37LatchLock;

#if VP37_TELEMETRY_ENABLED
/** @brief The pump as the bench telemetry prints it. */
typedef struct {
  float pidTimeUpdate;
  uint32_t controlLastUs, controlDtUs, controlSequence, pidDtUs;
  uint32_t controlExecUs;    /**< Execution time of the published step up to
                                its publication [us]. */
  uint32_t controlLateMaxUs; /**< Latest start after the deadline in the last
                                completed window of steps [us]. */
  uint32_t controlOverruns;  /**< Steps so far that started a whole period
                                late or more. */
  uint32_t cyclicDelayMs;    /**< Step delay of the running cyclic test [ms]. */
  const char *activeTestName;          /**< Running bench test, or NULL. */
  adjustometer_reading_t adjustometer; /**< Newest Adjustometer reading. */
  VP37Feedback feedback;
  VP37Demand demand;
  VP37Feedforward feedforward;
  VP37Pid pid;
  VP37Supply supply;
  VP37Thermal thermal;
  VP37Scan scan;
  VP37CurrentControl currentControl;
  VP37Output output;
  uint16_t latchLeadUs;    /**< Wanted lead of the write before the latch. */
  uint16_t latchProcessUs; /**< Smoothed read-to-write time [us]. */
  int16_t latchErrorUs;    /**< Latest lead error, measured minus wanted. */
} VP37Telemetry;

/**
 * @brief The pump as published at the end of a control step. The control core
 * writes it with a sequence counter, other cores copy it without a lock.
 * @note A copy for the reader: the pump keeps only the status, so its layout
 * is the same with and without VP37_TELEMETRY_ENABLED.
 */
typedef struct {
  VP37Status status;
  VP37Telemetry telemetry;
} VP37Snapshot;
#endif

/** @brief Private accumulator for one finite upper holding window. */
typedef struct {
  float elapsed;  /**< Window age [s]; negative before a staggered start. */
  float mean;     /**< Mean position [Hz]. */
  float m2;       /**< Sum of squared position deviations [Hz squared]. */
  uint32_t count; /**< Samples accumulated in this window. */
} VP37HoldingWindow;

/** @brief A diagnostic captured by the controller, never a live-state pointer.
 */
typedef struct {
  uint32_t code;   /**< Private diagnostic kind. */
  uint32_t timeUs; /**< Occurrence time from hal_micros(). */
  uint32_t value;  /**< First captured value. */
  uint32_t detail; /**< Second captured value. */
} VP37DiagnosticEvent;

/** @brief One controller producer and one console consumer per pump. */
typedef struct {
  hal_debug_events_t queue;       /**< Queue over the embedded storage. */
  VP37DiagnosticEvent records[4]; /**< Bounded storage; overflow drops logs. */
  uint32_t reportedDrops;         /**< Console-owned count already reported. */
  bool ready; /**< Producer publishes initialization before console access. */
} VP37Diagnostics;

/**
 * @brief One VP37 injection pump: lifecycle and timing, then one member per
 * unit of the module. The members are embedded, not pointed to, because the
 * published snapshot copies them; pointers would make the copy alias the live
 * state.
 */
typedef struct {
  bool vp37Initialized;
  VP37Diagnostics diagnostics; /**< Deferred faults, excluded from snapshots. */
  VP37Callbacks callbacks;     /**< Board services; optional ones filled with
                                  defaults by VP37_setCallbacks(). */
  bool servicesFixed; /**< VP37_init() has run: the board services and the
                         Adjustometer frame stay as they are, also after a
                         stop. */
  VP37AdjustometerReader adjustometer; /**< Last reading, reader state. */
  float pidTimeUpdate;
  uint32_t controlLastUs;
  uint32_t controlDtUs;
  uint32_t controlDueUs;  /**< Deadline of the next step on a fixed grid of
                               pidTimeUpdate periods [us, hal_micros()]. */
  uint32_t controlLateUs; /**< Start of the latest step after its deadline
                               [us]. */
  uint32_t controlLateWindowUs; /**< Latest start in the window of
                                     VP37_CONTROL_LATE_WINDOW_STEPS steps in
                                     progress, overruns excluded [us]. */
  uint32_t controlLateMaxUs; /**< The same for the last completed window; what
                                 the telemetry reports [us]. */
  uint32_t controlOverruns;  /**< Steps that started a whole period late or
                                  more; each starts a new grid. */
  uint32_t
      controlExecUs; /**< Execution time of the latest control step [us]. */
  uint32_t controlSequence;
  bool controlStarted;
  VP37LatchLock latchLock; /**< Grid phase against the quantity PWM latch. */
  bool pidStarted;
  uint32_t pidLastUs;
  uint32_t pidDtUs;
  uint32_t monitorLastMs; /**< Latest VP37_monitorAdjustometer() read
                               [ms, hal_millis()]. */
  bool monitorStarted;    /**< monitorLastMs holds a read. */
  VP37Feedback feedback;
  VP37Demand demand;
  VP37Feedforward feedforward;
  VP37Pid pid;
  VP37HoldingWindow upperHoldingWindows[2]; /**< Overlapping private history;
                                                excluded from snapshots. */
  VP37Supply supply;
  VP37Thermal thermal;
  VP37Scan scan;
  VP37CurrentControl currentControl;
  VP37Output output;
  /** The status as VP37_STATUS_WORD_* words, written and read with relaxed
   * atomic accesses only; read it with VP37_readStatus() or
   * VP37_readSnapshot(). */
  uint32_t published[VP37_STATUS_WORDS];
  uint32_t publishedSequence; /**< Odd while a step writes the snapshot. */
} VP37Pump;

#if VP37_TELEMETRY_ENABLED
/** @brief One control step; positions in Hz, elapsed time in us, output in PWM
 * counts. */
typedef struct {
  uint32_t us, dt,
      sequence;           /**< MCU timestamp, elapsed time and step number. */
  float requestedPercent; /**< Requested position [%]. */
  int32_t target, desired, measured,
      pwm;             /**< Target, slewed target, feedback and PWM. */
  float motionFF;      /**< Upward-motion component included in feedforward. */
  float ff, low, high; /**< Feedforward and effective correction limits. */
  float volts;         /**< Adjustometer supply reading, diagnostic (V). */
  float localVolts;    /**< Simultaneous local ECU ADC supply voltage (V). */
  float compensationInputVolts; /**< Fused voltage before hysteresis (V). */
  float compensationVolts;      /**< Supply voltage used for PWM scaling (V). */
  float voltageCorrection;      /**< Effective supply-voltage multiplier. */
  float mapTrim;  /**< Learned holding-map residual in the feedforward. */
  float fuelTemp; /**< Fuel temperature (C) used by control. */
  float temperatureCorrection; /**< Temperature multiplier used by this step. */
  float thermalScale;          /**< Multiplier after the rate limit. */
  hal_pid_terms_t terms; /**< Contributions and limits from the same step. */
  uint32_t rawHz, filteredHz, sampleNumber, measuredUs;
  uint32_t readUs;
  uint32_t cyclicDelayMs; /**< Active cyclic step delay, or zero otherwise. */
  uint32_t
      pidDtUs; /**< Elapsed time for a successful PID step; zero when held. */
  /* Keep narrow fields together: every padding byte repeats in the trace. */
  hal_status_t readStatus;
  uint16_t ageUs;
  uint8_t status; /**< Adjustometer status from this control step. */
  uint8_t retries;
  bool cycleVoltageUsed : 1; /**< Uses a fresh complete PWM-period supply mean.
                              */
  bool voltageOverRange : 1; /**< Supply reading above the calibrated range. */
  bool integralHold : 1;     /**< Settled-position integral hold is active. */
  bool softFloor : 1;
  bool hardwareClamp : 1;  /**< Active downstream bounds. */
  bool quantityAtRest : 1; /**< Quantity drive released at zero demand. */
  bool fresh : 1;
  bool motionIntegralHold : 1; /**< Conditional I hold from the same step. */
  bool upperHolding : 1; /**< Upper holding servo is active in this step. */
} VP37TraceSample;
JB_STATIC_ASSERT(sizeof(VP37TraceSample) <= 148U,
                 "VP37 trace record exceeds its RP2040 RAM budget");

/** @brief One consecutive control step for bench metrics. Times are MCU
 * microseconds; position and frequencies are Hz. Latch timing belongs to the
 * latest reduced current scan, which may precede this control step. */
typedef struct {
  uint32_t us, dt, sequence;
  int32_t target, desired, measured, pwm;
  uint32_t rawHz, filteredHz, sampleNumber, measuredUs, readUs, pidDtUs;
  uint32_t cyclicDelayMs, driveSamples, latchUs, latchPeriodUs, commandUs;
  float thermalScale, requestedPercent;
  hal_status_t readStatus;
  uint16_t ageUs;
  uint8_t status;
  bool fresh, driveUsed, latchValid, commandMatched, quantityAtRest;
} VP37MetricSample;

/** @brief Audit of a completed metric stream, including empty captures.
 * A reader must receive every sample from firstSequence through lastSequence
 * and reject overflow, gaps or a missing completion record. */
typedef struct {
  uint32_t startedUs, finishedUs, samples, firstSequence, lastSequence;
  bool overflow;
} VP37MetricResult;

/** @brief One calibration window sample, retained until USB export. */
typedef struct {
  adjustometer_reading_t reading; /**< Exact input used by the estimator. */
  uint32_t us;                    /**< ECU timestamp [us]. */
  uint16_t pwm;                   /**< Applied command. */
  uint8_t phase;                  /**< VP37CalibrationPhase for this window. */
} VP37CalibrationSample;

/** @brief Calibration outcome paired with the retained samples. */
typedef struct {
  uint32_t startedUs, finishedUs; /**< ECU timestamps [us]. */
  uint32_t samples;               /**< Retained qualification samples. */
  int32_t minimum, maximum; /**< Qualified endpoints [Hz]; zero for an endpoint
                               that did not settle. */
  int16_t fuelTempDeciC;    /**< Reference fuel temperature [0.1 C]. */
  bool fuelTempValid;       /**< The reference fuel temperature is usable. */
  bool minSettled, maxSettled, valid;
  bool overflow;     /**< True if any sample could not be retained. */
  bool startupCheck; /**< The passive window before choosing an axis. */
  bool restSettled;
  uint32_t sweepFinishedUs; /**< End of MIN/MAX, before the return window. */
  uint32_t sweepSamples;    /**< Number of MIN/MAX samples in the export. */
  int32_t restPosition;     /**< Qualified start/return position [Hz]. */
  VP37CalibrationSource axisSource;
  int32_t axisMin;
  int32_t axisMiddle;
  int32_t axisMax;
  int32_t referenceRestHz;
  int32_t referenceTopHz;
  int16_t referenceFtDeciC;
  bool
      probe; /**< True for a diagnostic pulse that leaves calibration intact. */
  uint16_t probePwm; /**< Command of the diagnostic pulse. */
  int32_t
      probeMaximum; /**< Measured probe position [Hz]; valid if maxSettled. */
} VP37CalibrationResult;
#endif

/**
 * @brief Copy the status part of the published snapshot without a lock.
 * @param self Pump; only its published snapshot is read.
 * @param out Non-NULL destination.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_ENOENT before the first
 * publication, or HAL_EAGAIN when every attempt overlapped a publication;
 * @p out is undefined unless HAL_OK.
 */
hal_status_t VP37_readStatus(const VP37Pump *self, VP37Status *out);

#if VP37_TELEMETRY_ENABLED
/** @brief Copy the whole published snapshot without a lock; results as
 * VP37_readStatus(). */
hal_status_t VP37_readSnapshot(const VP37Pump *self, VP37Snapshot *out);

/**
 * @brief Wait, on a core other than the control core, until the pump
 * publishes again.
 * @param self Pump; only its publication counter is read.
 * @param timeoutUs Longest wait [us].
 * @return True when a publication ended during the wait.
 * @note This prefers the interval between control steps for formatting, but
 * cannot guarantee that formatting ends before the next step. Both cores
 * share XIP bandwidth. The control core never waits for the caller.
 */
bool VP37_waitForPublication(const VP37Pump *self, uint32_t timeoutUs);

/* The trace buffer passes between the cores without a lock: the control core
 * records a capture and hands it over complete, the reading core drains it and
 * hands the buffer back. */
/** @brief Start a capture on the control core. Non-NULL self must be running.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_EBUSY if capturing/draining,
 * or HAL_EAGAIN when control is inactive. */
hal_status_t VP37_startTrace(const VP37Pump *self);
/** @brief Arm a descent capture on the control core, retaining the step before
 * the first measured0.3pp descent under the motion gate. A released demand or
 * stopped controller completes a partial capture without waiting for motion.
 * @param self Running controller; non-NULL, full profile and motion gate on.
 * @return The same statuses as VP37_startTrace, or HAL_ESTATE for a missing
 * research profile or motion gate. */
hal_status_t VP37_startTraceOnDescent(const VP37Pump *self);
/** @brief Take the next sample of a completed capture; non-NULL sample. A
 * stopped controller completes a partial capture. Error leaves sample
 * unchanged.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_EAGAIN while recording, or
 * HAL_ENOENT. */
hal_status_t VP37_readTrace(VP37TraceSample *sample);
/** @brief Consume the drained capture's completion on the reading core.
 * Call after each read batch, before reading another capture.
 * @param count Non-NULL; receives the actual sample count, including zero.
 * @return HAL_OK once per drained capture, HAL_EINVAL for NULL or HAL_EAGAIN
 * when no completion is pending. Error leaves count unchanged. */
hal_status_t VP37_takeTraceCompletion(uint32_t *count);
/** @brief Whether a capture is armed or recording. */
bool VP37_traceCapturing(void);
/** @brief Print a non-NULL captured sample. */
void VP37_showTrace(const VP37TraceSample *sample);

/** @brief Start streaming consecutive steps on the control core.
 * @param self Running pump, non-NULL.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_EAGAIN if stopped, or HAL_EBUSY
 * while a trace, calibration or previous stream still owns the shared buffer.
 * The producer never waits. A full buffer ends the stream with overflow. */
hal_status_t VP37_startMetricStream(const VP37Pump *self);
/** @brief End a stream on the control core, retaining samples for the reader.
 * @return HAL_OK, or HAL_ENOENT when no stream is recording. */
hal_status_t VP37_stopMetricStream(void);
/** @brief Copy the next step on the single reading core, even during capture.
 * @param sample Non-NULL destination, unchanged on failure.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_EAGAIN when temporarily empty,
 * or HAL_ENOENT when inactive or completely drained. */
hal_status_t VP37_readMetricSample(VP37MetricSample *sample);
/** @brief Take the audit after draining a stopped stream, releasing its buffer.
 * Call only on the reading core; NULL returns HAL_EINVAL, pending/inactive
 * returns HAL_EAGAIN. The destination changes only on HAL_OK. */
hal_status_t VP37_takeMetricResult(VP37MetricResult *result);
/** @brief Format one VP37 N line including CRLF for a single serial write.
 * @param sample Non-NULL recorded step.
 * @param buffer Non-NULL destination; 480 bytes cover normal controller values.
 * @param capacity Buffer size including the terminator, greater than zero.
 * @return HAL_OK, HAL_EOVERFLOW when the line does not fit, or HAL_EINVAL for
 * invalid arguments including nonfinite/out-of-range percent or scale
 * (percent -1..100, scale 0..10). thr10 is percent times 10; tsc10000 is scale
 * times 10000, rounded to the nearest integer. On HAL_OK, pass the buffer
 * to hal_serial_print(); it has no debug prefix and needs no extra newline. */
hal_status_t VP37_formatMetricSample(const VP37MetricSample *sample,
                                     char *buffer, size_t capacity);
/** @brief Print a completed stream audit as VP37 STREAM END. */
void VP37_showMetricResult(const VP37MetricResult *result);
/** @brief Drain one calibration sample on the console core.
 * @param sample Non-NULL output, unchanged on failure.
 * @return HAL_OK, HAL_EINVAL for NULL, HAL_EAGAIN during recording, or
 * HAL_ENOENT when no unread sample remains. */
hal_status_t VP37_readCalibrationTrace(VP37CalibrationSample *sample);
/** @brief Consume the calibration outcome after draining its samples.
 * @param result Non-NULL output, unchanged on failure.
 * @return HAL_OK once, HAL_EINVAL for NULL, or HAL_EAGAIN until drained.
 * Consuming the result releases the shared buffer for normal RAM traces. */
hal_status_t VP37_takeCalibrationResult(VP37CalibrationResult *result);
/** @brief Export a bounded batch after a USB host connects; console core. */
void VP37_showCalibration(void);
#endif

typedef enum {
  VP37_INIT_OK = 0,
  VP37_INIT_ALREADY_INITIALIZED,
  VP37_INIT_BASELINE_NOT_READY,
  VP37_INIT_PID_CREATE_FAILED,
  VP37_INIT_CALIBRATION_FAILED, /**< The windows ran but qualified no axis. */
  VP37_INIT_OUTPUT_UNAVAILABLE, /**< No board services or no drive outputs. */
  VP37_INIT_CALIBRATION_INTERRUPTED /**< A guarded calibration stopped on its
                                       permission check or an invalid
                                       reading. */
} VP37InitStatus;

/**
 * @brief Short human-readable name of one VP37_init() result.
 * @return Static string; "unknown" for a value outside the enum.
 */
const char *VP37_initStatusName(VP37InitStatus status);

/**
 * @brief Install the board services of one pump.
 * @param self Pump that is not running.
 * @param callbacks Table with at least the two PWM writes, both stop-valve
 * functions and the Adjustometer transfer; it is copied, and missing optional
 * entries get defaults.
 * @return HAL_OK, HAL_EINVAL for NULL or a missing required entry, HAL_ESTATE
 * once VP37_init() has run, also after a stop: the control core uses them
 * without a lock.
 */
hal_status_t VP37_setCallbacks(VP37Pump *self, const VP37Callbacks *callbacks);

/**
 * @brief Read the Adjustometer once through the adjustometerTransfer service.
 * @note One transaction reads the diagnostic extension and fast feedback.
 * Invalid optional diagnostics do not invalidate or retry valid feedback.
 * @return The new reading; a failed read returns the previous values with
 * commOk cleared.
 */
adjustometer_reading_t VP37_readAdjustometer(VP37Pump *self);

/**
 * @brief Read the diagnostic extension on top of a reading.
 * @param self Pump whose adjustometerTransfer is used; nothing else of it is
 * read or changed.
 * @param reading Reading, for example from a snapshot, whose extension fields
 * are filled on success and left alone otherwise.
 * @return True when a coherent version-2 extension was received; signed
 * deviation is calculated from its signal frequency and baseline.
 */
bool VP37_readAdjustometerExtended(const VP37Pump *self,
                                   adjustometer_reading_t *reading);

/**
 * @brief Compute the available positive PID correction for a temperature.
 * @param fuelTempC Adjustometer fuel-temperature reading in degrees Celsius.
 * @param adjustometerStatus Latest Adjustometer status-bit field.
 * @param pwmFeedForward Nominal feedforward at the current requested position.
 * @return Positive PID correction limit in nominal-voltage PWM counts.
 * @note A broken or implausible temperature signal falls back to the original
 *       cold limit, so a sensor fault can never request extra actuator drive.
 */
float VP37_computePositiveCorrectionLimit(float fuelTempC,
                                          uint8_t adjustometerStatus,
                                          float pwmFeedForward);

/**
 * @brief Initialize the VP37 inner quantity-control loop and calibrate
 * Adjustometer limits.
 * @return Initialization status code.
 * @note Functionally this brings up the project-local N146/G149-like path.
 *       Adjustometer remains only G149-like, not a literal OEM G149.
 */
VP37InitStatus VP37_init(VP37Pump *self);

/** @brief Opaque calibration reference passed to the storage services. */
typedef struct VP37CalibrationReference VP37CalibrationReference;

/** @brief Optional startup services, used synchronously on the startup core. */
typedef struct {
  hal_status_t (*load)(VP37CalibrationReference *reference);
  hal_status_t (*save)(const VP37CalibrationReference *reference);
  /** @brief True when calibration may drive the actuator and write the
   * flash record. Asked before the attempt and on every sample while the
   * command is above zero; a refusal interrupts the attempt. */
  bool (*calibrationPermitted)(void);
  /** @brief True: the start closes the stop valve before the calibration,
   * keeps it closed, and opens it only once an axis qualified; a valve that
   * does not read back open interrupts the start. False: the start neither
   * switches nor reads the valve, which stays with the board. */
  bool closesStopValve;
} VP37CalibrationStorage;

#if defined(HAL_ENABLE_KV)
/** @brief Read the versioned VP37 record from the board's open HAL KV store. */
hal_status_t VP37_loadCalibrationFromKv(VP37CalibrationReference *reference);
/** @brief Write the VP37 record to the board's open HAL KV store. */
hal_status_t
VP37_saveCalibrationToKv(const VP37CalibrationReference *reference);
/** @brief Delete the VP37 record; an absent record is already cleared. */
hal_status_t VP37_clearCalibrationFromKv(void);
/** @brief Whether the store holds a VP37 record this build would load. */
bool VP37_hasCalibrationInKv(void);
#endif

/**
 * @brief Start with a retained axis or learn it from two agreeing sweeps.
 * @param self Pump configured with VP37_setCallbacks().
 * @param storage Storage and safety services, or NULL for one normal sweep.
 * @return The same startup results as VP37_init(). With @p storage,
 * VP37_INIT_CALIBRATION_INTERRUPTED means that its calibrationPermitted()
 * refused, a stop valve the call switches did not open afterwards, the drive
 * was forbidden or a reading was invalid; VP37_INIT_CALIBRATION_FAILED means
 * that the windows ran without qualifying an axis.
 * @note Without @p storage, or with its closesStopValve set, the call closes
 * the stop valve first and keeps it closed for the whole calibration, so the
 * pump delivers no fuel while the sweeps move the actuator; it opens the
 * valve only after an axis qualifies. Otherwise it leaves the valve alone.
 * Call before allowing other cores to control the pump or read its
 * calibration trace. The storage object is used only during this call. A
 * pump that failed to start may call it again.
 */
VP37InitStatus VP37_initWithCalibration(VP37Pump *self,
                                        const VP37CalibrationStorage *storage);

/**
 * @brief Read fresh feedback and recheck the supply, baseline and board
 * permission before restoring fuel delivery.
 * @param self Pump exclusively owned by the caller, with its callbacks set.
 * @param baselineHz Baseline from before the calibration handover or pause.
 * @return True only when the axis and drive still qualify.
 */
bool VP37_checkDriveHandover(VP37Pump *self, uint32_t baselineHz);

/**
 * @brief Reduce the newest completed scan block and publish the observation.
 * @param self Non-NULL pump owned by the calling control core.
 * @return HAL_EAGAIN when no new block was available, otherwise the reduce
 * status; a rejected block still updates cycleResult for the report.
 * @note Core 1, once per control step. Publishing follows the observation
 * switch; the report fields are updated regardless of it.
 */
hal_status_t VP37_serviceCurrentScan(VP37Pump *self);

#if VP37_TELEMETRY_ENABLED
/**
 * @brief Print the `VP37 IPULSE` report for the newest reduced block.
 * @param snapshot Non-NULL snapshot from VP37_readSnapshot().
 * @note Bench telemetry; absent without VP37_TELEMETRY_ENABLED.
 */
void VP37_showCurrentPulse(const VP37Snapshot *snapshot);
#endif

/**
 * @brief Process one cycle of the VP37 inner quantity-actuator loop.
 *
 * A step runs once its deadline has passed. Deadlines lie on a fixed grid of
 * pidTimeUpdate periods, so a late start does not move the next deadline; a
 * step a whole period late or more starts a new grid instead of a burst of
 * steps.
 * @note This is the low-level N146/G149-like loop. Higher-level requested-fuel-
 *       quantity arbitration is still represented only partially in the current
 * code.
 */
void VP37_process(VP37Pump *self);

/**
 * @brief Read the Adjustometer of a pump that is not controlled.
 *
 * A pump not started yet, stopped, or whose calibration failed still reads one
 * frame every VP37_ADJ_MONITOR_PERIOD_MS and publishes it: the fuel
 * temperature and the supply stay current, and the Adjustometer sees its host
 * whenever the bus works, also while its frames are rejected for control.
 * The same pass reads the ECU supply divider into supply.localVolts, which
 * the telemetry reports as Vl.
 * @param self Pump; NULL, an initialized pump or one without board services
 *        does nothing.
 * @note Only the core that owns the pump calls it. VP37_process() calls it
 *       for a pump that is not initialized; core 0 calls it while it holds the
 *       pump between calibration attempts.
 */
void VP37_monitorAdjustometer(VP37Pump *self);

/** @brief Whether the supply allows a start-up calibration step.
 * @return True while the ECU supply reading lies from ADJ_VOLTAGE_MIN_TV up to
 * the overvoltage level (17 V). The Adjustometer's voltage flag has no say.
 * @note Reads the ECU supply divider once; any core that owns the pump may
 * call it. The ECU start waits on it before it repeats a calibration that
 * ended with the supply out of this range. */
bool VP37_calibrationSupplyValid(void);

/**
 * @brief Tell whether the next control step is due within a margin.
 * @param self Pump; NULL is never due.
 * @param nowUs hal_micros() of the check.
 * @param marginUs Time before the deadline that already counts as due [us].
 * @return true before the first step, when the deadline has passed, or when
 *         it comes within marginUs.
 * @note Lets the control-loop core keep other work away from the deadline.
 */
bool VP37_controlDueWithin(const VP37Pump *self, uint32_t nowUs,
                           uint32_t marginUs);

/**
 * @brief Open or close the pump's stop valve.
 * @param self VP37 controller instance issuing the command.
 * @param open True lets the pump deliver fuel, false cuts the fuel off.
 * @note The valve plays the part of the OEM N109 stop solenoid. It does not
 * switch the actuator supply.
 */
void VP37_setStopValveOpen(VP37Pump *self, bool open);

/** @brief Latch control off, remove PWM and close the stop valve. Non-NULL
 * self; restart requires initialization. */
void VP37_stop(VP37Pump *self);

/** @brief Whether the pump runs with a calibrated stroke and can take a
 * demand; control core. */
bool VP37_isReady(const VP37Pump *self);

/** @brief Print a bounded batch of captured diagnostics on the console core.
 * @param self Pump with a single control producer and this console consumer.
 * @note May wait for the console transport. Never call from the control loop.
 * Stalling this function only fills the queue; it cannot delay a safety stop.
 */
void VP37_printEvents(VP37Pump *self);

/**
 * @brief Read the stop valve output back.
 * @return True while the valve is commanded open; false when it is closed or
 * the pump has no board services.
 */
bool VP37_isStopValveOpen(VP37Pump *self);

#if VP37_TELEMETRY_ENABLED
/**
 * @brief Print VP37 controller state for diagnostics.
 * @param self Unused; retained for source compatibility, may be NULL.
 * @param snapshot Snapshot from VP37_readSnapshot().
 * @note Formats only the published snapshot; no sensor I/O. Bench telemetry;
 * absent without
 * VP37_TELEMETRY_ENABLED.
 */
void VP37_showDebug(const VP37Pump *self, const VP37Snapshot *snapshot);
#endif

/**
 * @brief Set the VP37 timing-actuator output as a normalized angle command.
 * @param self VP37 controller instance issuing the command.
 * @param angle Requested timing angle in the 0..100 range.
 * @note In OEM terminology this is closest to commanding the N108
 * start-of-injection actuator path. Closed-loop G80/G28 SOI feedback is not
 * implemented here yet.
 */
void VP37_setInjectionTiming(VP37Pump *self, int32_t angle);

/**
 * @brief Set the quantity actuator's position in percent of the stroke.
 * @param self Controller instance; NULL returns HAL_EINVAL.
 * @param percent Position across the usable stroke, clamped to 0..100%;
 * 100 % is VP37_PHYSICAL_LIMIT_PERCENT of the calibrated travel.
 * @return HAL_OK on acceptance, HAL_ESTATE before calibration, or HAL_EINVAL
 * for NULL/non-finite input. A non-finite value requests zero when calibrated.
 * @note This is the unit engine control works in: the percentage is mapped
 * onto the usable part of the stroke, so the same number means the same
 * position whatever the calibration produced. Every source then shares one
 * ramp, feedforward, PID and set of limits.
 * Analog sensor conditioning belongs to the sensor layer. Call on the control
 * core. Zero follows the shared descent and release policy.
 */
hal_status_t VP37_setPositionDemandPercentage(VP37Pump *self, float percent);

/**
 * @brief Set the quantity actuator's position in stroke units.
 * @param self Controller instance; NULL returns HAL_EINVAL.
 * @param value Position [stroke units], clamped to the range between
 * VP37_getPositionDemandMinValue() and VP37_getPositionDemandMaxValue().
 * @return HAL_OK on acceptance, HAL_EINVAL for NULL, or HAL_ESTATE before
 * calibration.
 * @note The unit the position loop itself works in, so a caller addressing a
 * measured or recorded position hits it exactly instead of through a
 * percentage that rounds. Everything past the entry point is shared with
 * VP37_setPositionDemandPercentage(), including the percent the telemetry
 * reports. Zero percent, not the bottom in stroke units, releases the drive.
 */
hal_status_t VP37_setPositionDemandValue(VP37Pump *self, int32_t value);

/** @brief Inclusive scale for the full calibrated stroke: the stroke units. */
#define VP37_POSITION_NORMALIZED_MAX 8192U

/**
 * @brief Read the latest published actuator position in
 * 0..VP37_POSITION_NORMALIZED_MAX [stroke units].
 * @return HAL_OK, HAL_EINVAL for a NULL argument, HAL_ESTATE without valid
 * position feedback, or the status of the coherent publication.
 * @note Safe to call from another core.
 */
hal_status_t VP37_readPositionNormalized(const VP37Pump *self, uint16_t *value);

/** @brief Usable upper demand limit on the normalized axis, zero before
 * calibration. Call on the pump owner's core. */
uint16_t VP37_getPositionDemandLimitNormalized(const VP37Pump *self);

/**
 * @brief Set demand on the full calibrated stroke,
 * 0..VP37_POSITION_NORMALIZED_MAX [stroke units].
 * @return HAL_OK, HAL_EINVAL above VP37_POSITION_NORMALIZED_MAX or for a NULL
 * pump, or HAL_ESTATE without an axis. The usual physical demand limit
 * applies.
 * @note Call on the pump owner's core.
 */
hal_status_t VP37_setPositionDemandNormalized(VP37Pump *self, uint16_t value);

/**
 * @brief Lowest position VP37_setPositionDemandValue() accepts.
 * @param self Controller instance to inspect.
 * @return Bottom of the stroke [stroke units], or VP37_POSITION_NONE for NULL
 * and before calibration.
 */
int32_t VP37_getPositionDemandMinValue(const VP37Pump *self);

/**
 * @brief Highest position VP37_setPositionDemandValue() accepts.
 * @param self Controller instance to inspect.
 * @return The physical limit of the stroke (VP37_PHYSICAL_LIMIT_PERCENT of the
 * travel) [stroke units], or VP37_POSITION_NONE for NULL and before
 * calibration.
 */
int32_t VP37_getPositionDemandMaxValue(const VP37Pump *self);

/**
 * @brief Whether a physical limit of the stroke may be installed.
 * @param percent Share of the calibrated travel [%].
 * @return true for a finite value above VP37_PERCENT_MIN and at most
 * VP37_PERCENT_MAX, the range VP37_PHYSICAL_LIMIT_PERCENT is checked against
 * at compile time; the bench applies the same rule to a limit set at runtime.
 */
bool VP37_physicalLimitValid(float percent);

#ifdef __cplusplus
}
#endif

#endif
