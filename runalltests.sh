#!/usr/bin/env bash
# =============================================================================
# runalltests.sh
#
# Run the Fiesta multi-module quality gates locally, inspired by the
# JaszczurHAL runalltests workflow.
#
# Gates (in order):
#   1. Tool presence check and the host tooling tests
#   2. Host runtime tests for all modules (cmake + ctest)
#   3. Static analysis: cppcheck (modules with "analysis": ["cppcheck"])
#   4. MISRA screening of src/common/vp37 and src/Adjustometer against the
#      deviation register
#   5. Duplicate detection: PMD CPD (production code per module, host tests
#      and Python together; scripts/fiesta_cpd.cmake)
#   6. Valgrind memcheck targets for all modules
#   7. clang-tidy targets for all modules
#
# Covered modules: every module with "hostTests" in modules.json.
#
# Logs: .build/gate/<step>.log. Each run empties the directory first, so the
# logs of the last run stay there for inspection.
#
# Usage:
#   ./runalltests.sh
#   ./runalltests.sh -j8
#   ./runalltests.sh --skip-cppcheck
#   ./runalltests.sh --skip-valgrind
#   ./runalltests.sh --skip-clang-tidy
#   ./runalltests.sh --help
# =============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

RED='\033[0;31m'
GREEN='\033[0;32m'
CYAN='\033[0;36m'
BOLD='\033[1m'
NC='\033[0m'

info()   { echo -e "${CYAN}[INFO]${NC} $*"; }
pass()   { echo -e "${GREEN}[PASS]${NC} $*"; }
fail()   { echo -e "${RED}[FAIL]${NC} $*"; }
header() {
    echo -e "\n${BOLD}══════════════════════════════════════════════════════════════${NC}"
    echo -e "${BOLD}  $*${NC}"
    echo -e "${BOLD}══════════════════════════════════════════════════════════════${NC}"
}

run_logged() {
    local log_file="$1"
    shift

    if ! "$@" 2>&1 | tee "${log_file}"; then
        fail "Command failed: $*"
        if [[ -s "${log_file}" ]]; then
            echo ""
            tail -80 "${log_file}"
        fi
        exit 1
    fi
}

JOBS="$(nproc 2>/dev/null || echo 4)"
SKIP_CPPCHECK=0
SKIP_VALGRIND=0
SKIP_CLANG_TIDY=0
STAGE_WORKER=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        -j|--jobs)
            JOBS="$2"
            shift 2
            ;;
        -j*)
            JOBS="${1#-j}"
            shift
            ;;
        --skip-cppcheck)
            SKIP_CPPCHECK=1
            shift
            ;;
        --skip-valgrind)
            SKIP_VALGRIND=1
            shift
            ;;
        --skip-clang-tidy)
            SKIP_CLANG_TIDY=1
            shift
            ;;
        --run-stage)
            [[ $# -ge 2 && -n "$2" ]] || { fail "missing stage worker name"; exit 1; }
            STAGE_WORKER="$2"
            shift 2
            ;;
        -h|--help)
            awk 'NR >= 4 { if ($0 ~ /^# =/) exit; print }' "$0"
            exit 0
            ;;
        *)
            echo "Unknown option: $1"
            exit 1
            ;;
    esac
done

GATE_LOG_DIR="${SCRIPT_DIR}/.build/gate"

# shellcheck source=src/common/scripts/fiesta-modules.sh
source "${SCRIPT_DIR}/src/common/scripts/fiesta-modules.sh"

# name:source_dir:build_dir
MODULE_MATRIX=("${FIESTA_HOST_TEST_MODULES[@]}")

# Prints the build directory of a host-tested module.
module_build_dir() {
    local entry name build_rel
    for entry in "${MODULE_MATRIX[@]}"; do
        IFS=':' read -r name _ build_rel <<< "${entry}"
        if [[ "${name}" == "$1" ]]; then
            printf '%s\n' "${build_rel}"
            return 0
        fi
    done
    return 1
}

# Prints the log name of a module step; Debug keeps the bare module name.
module_log_name() {
    if [[ "$2" == Debug ]]; then
        printf '%s\n' "$1"
    else
        printf '%s_%s\n' "$1" "$2"
    fi
}

configure_build_and_test_module() {
    local name="$1"
    local src_rel="$2"
    local build_rel="$3"
    local build_type="${4:-Debug}"
    local log_name
    log_name="$(module_log_name "${name}" "${build_type}")"

    local src_abs="${SCRIPT_DIR}/${src_rel}"
    local build_abs="${SCRIPT_DIR}/${build_rel}"

    info "[${name}/${build_type}] configuring"
    run_logged "${GATE_LOG_DIR}/${log_name}_configure.log" \
        cmake -S "${src_abs}" -B "${build_abs}" \
            -DCMAKE_BUILD_TYPE="${build_type}" \
            -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

    info "[${name}/${build_type}] building"
    run_logged "${GATE_LOG_DIR}/${log_name}_build.log" \
        cmake --build "${build_abs}" --parallel "${JOBS}"

    info "[${name}/${build_type}] running ctest (runtime-only, static-analysis label excluded)"
    local gui_runner=()
    if [[ "${name}" == "SerialConfigurator" ]]; then
        gui_runner=(bash "${SCRIPT_DIR}/scripts/sc-with-display.sh")
    fi
    run_logged "${GATE_LOG_DIR}/${log_name}_ctest.log" \
        "${gui_runner[@]}" ctest --test-dir "${build_abs}" --progress --output-on-failure -LE static-analysis

    pass "[${name}/${build_type}] host tests passed"
}

run_module_target() {
    local name="$1"
    local build_rel="$2"
    local target="$3"
    local build_type="${4:-Debug}"
    local log_name
    log_name="$(module_log_name "${name}" "${build_type}")"

    local build_abs="${SCRIPT_DIR}/${build_rel}"
    info "[${name}/${build_type}] running target: ${target}"
    local gui_runner=()
    if [[ "${name}" == "SerialConfigurator" && "${target}" == "check-valgrind" ]]; then
        gui_runner=(bash "${SCRIPT_DIR}/scripts/sc-with-display.sh")
    fi
    run_logged "${GATE_LOG_DIR}/${log_name}_${target}.log" \
        "${gui_runner[@]}" cmake --build "${build_abs}" --target "${target}" --parallel "${JOBS}"
    pass "[${name}/${build_type}] ${target} passed"
}

gate_tools() {
    header "Gate 1/7: Checking required tools"

    REQUIRED_TOOLS=(cmake ctest gcc g++ make python3 git java)
    if [[ "${SKIP_VALGRIND}" -eq 0 ]]; then
        REQUIRED_TOOLS+=(valgrind)
    fi
    if [[ "${SKIP_CLANG_TIDY}" -eq 0 ]]; then
        REQUIRED_TOOLS+=(clang-tidy run-clang-tidy)
    fi

    missing=0
    for tool in "${REQUIRED_TOOLS[@]}"; do
        if command -v "${tool}" >/dev/null 2>&1; then
            printf '  %-20s %s\n' "${tool}" "$(command -v "${tool}")"
        else
            fail "MISSING: ${tool}"
            missing=1
        fi
    done

    # The cppcheck and MISRA gates run the cppcheck build pinned by JaszczurHAL;
    # its launcher names the repair command when that build is not ready.
    if cppcheck_version="$("${SCRIPT_DIR}/src/JaszczurHAL/scripts/cppcheck.sh" --version 2>&1)"; then
        printf '  %-20s %s\n' "cppcheck" "${cppcheck_version}"
    else
        fail "${cppcheck_version}"
        missing=1
    fi

    if [[ "${missing}" -ne 0 ]]; then
        fail "Missing required tools. Install prerequisites and retry."
        exit 1
    fi

    pass "All required tools present."

    run_logged "${GATE_LOG_DIR}/tooling_tests.log" \
        cmake -P tests/check_tooling.cmake
}

gate_host() {
    header "Gate 2/7: Host runtime tests for all modules"
    for entry in "${MODULE_MATRIX[@]}"; do
        IFS=':' read -r name src_rel build_rel <<< "${entry}"
        configure_build_and_test_module "${name}" "${src_rel}" "${build_rel}"
        # CI tests every module on its Release build; the gate checks both.
        configure_build_and_test_module "${name}" "${src_rel}" "${build_rel}/release" Release
    done
    pass "All module host tests passed."
}

gate_cppcheck() {
    header "Gate 3/7: Static analysis - cppcheck (${FIESTA_CPPCHECK_MODULES[*]})"
    for name in "${FIESTA_CPPCHECK_MODULES[@]}"; do
        run_module_target "${name}" "$(module_build_dir "${name}")" "check-cppcheck"
    done
    pass "cppcheck gate passed."
}

gate_misra() {
    # The VP37 module and the Adjustometer are kept at zero active MISRA
    # findings; anything outside the deviation register stops the gate. The rest
    # of src/ECU stays a screening snapshot (MISRA.md).
    header "Gate 4/7: MISRA - src/common/vp37 and src/Adjustometer"
    run_logged "${GATE_LOG_DIR}/misra_vp37.log" \
        bash src/ECU/misra/check_misra.sh -q \
        --fail-paths '^\.\./common/(vp37/|adjustometer_|fiesta_|vp37_drive_config)'
    run_logged "${GATE_LOG_DIR}/misra_adjustometer.log" \
        bash src/ECU/misra/check_misra.sh -q --project src/Adjustometer \
        --fail-paths '^[^.]|^/|^\.\./common/(vp37/|adjustometer_|fiesta_|vp37_drive_config)'
    pass "MISRA gate passed: no findings outside the deviation register."
}

gate_cpd() {
    header "Gate 5/7: Duplicate detection - PMD CPD"
    run_logged "${GATE_LOG_DIR}/cpd.log" cmake -P scripts/fiesta_cpd.cmake
    pass "PMD CPD found no duplicate groups."
}

gate_valgrind() {
    header "Gate 6/7: Valgrind memcheck targets"
    run_logged "${GATE_LOG_DIR}/modules_valgrind.log" \
        cmake -DFIESTA_TOOL_MEMCHECK=ON -P scripts/fiesta_tool.cmake
    for entry in "${MODULE_MATRIX[@]}"; do
        IFS=':' read -r name _ build_rel <<< "${entry}"
        run_module_target "${name}" "${build_rel}" "check-valgrind"
        # CI runs memcheck on the Release build.
        run_module_target "${name}" "${build_rel}/release" "check-valgrind" Release
    done
    pass "Valgrind gate passed for all modules."
}

gate_clang_tidy() {
    header "Gate 7/7: clang-tidy targets"
    for entry in "${MODULE_MATRIX[@]}"; do
        IFS=':' read -r name _ build_rel <<< "${entry}"
        run_module_target "${name}" "${build_rel}" "check-clang-tidy"
        # CI runs clang-tidy on the Release compile database.
        run_module_target "${name}" "${build_rel}/release" "check-clang-tidy" Release
    done
    pass "clang-tidy gate passed for all modules."
}

if [[ -n "${STAGE_WORKER}" ]]; then
    SKIP_VALGRIND="${FIESTA_GATE_SKIP_VALGRIND:-0}"
    SKIP_CLANG_TIDY="${FIESTA_GATE_SKIP_CLANG_TIDY:-0}"
    case "${STAGE_WORKER}" in
        tools|host|cppcheck|misra|cpd|valgrind|clang-tidy)
            "gate_${STAGE_WORKER//-/_}"
            ;;
        *) fail "Unknown stage: ${STAGE_WORKER}"; exit 1 ;;
    esac
    exit 0
fi

mkdir -p "${GATE_LOG_DIR}"
rm -f "${GATE_LOG_DIR}"/*.log
stages=(tools host)
[[ "${SKIP_CPPCHECK}" -ne 0 ]] || stages+=(cppcheck)
stages+=(misra cpd)
[[ "${SKIP_VALGRIND}" -ne 0 ]] || stages+=(valgrind)
[[ "${SKIP_CLANG_TIDY}" -ne 0 ]] || stages+=(clang-tidy)

hal_root="${SCRIPT_DIR}/src/JaszczurHAL"
# The current release pin stays usable until it includes the native scheduler.
if [[ -f "${hal_root}/tools/jh/src/jh_cli_gate.c" ]]; then
    jh_result="$(mktemp)"
    trap 'rm -f "${jh_result}"' EXIT
    cmake "-DJH_ROOT=${hal_root}" "-DJH_RESULT_FILE=${jh_result}" \
        -P "${hal_root}/scripts/jh_bootstrap.cmake" >&2
    export JH_EXECUTABLE="$(head -n 1 "${jh_result}")" JH_EXECUTABLE_ROOT="${hal_root}"
    gate_args=()
    for stage in "${stages[@]}"; do
        gate_args+=(--stage "${stage}")
    done
    FIESTA_GATE_SKIP_VALGRIND="${SKIP_VALGRIND}" FIESTA_GATE_SKIP_CLANG_TIDY="${SKIP_CLANG_TIDY}" \
    "${JH_EXECUTABLE}" gate run --root "${SCRIPT_DIR}" --entry "${SCRIPT_DIR}/runalltests.sh" \
        --tool "${BASH}" --jobs "${JOBS}" --output "${GATE_LOG_DIR}/stage-times.tsv" "${gate_args[@]}"
else
    SECONDS=0
    for stage in "${stages[@]}"; do
        "gate_${stage//-/_}"
    done
    echo "  Total time: ${SECONDS}s"
fi

echo ""
echo -e "${BOLD}══════════════════════════════════════════════════════════════${NC}"
echo -e "${GREEN}${BOLD}  ALL REQUESTED GATES PASSED ✓${NC}"
echo -e "${BOLD}══════════════════════════════════════════════════════════════${NC}"
echo ""
tested_modules=()
for entry in "${MODULE_MATRIX[@]}"; do
    tested_modules+=("${entry%%:*}")
done
echo "  Modules tested: ${tested_modules[*]}"
echo ""
