#!/usr/bin/env bash

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: check_misra.sh [options]

Run a project-local MISRA screening pass using cppcheck's MISRA addon.
The default project is src/ECU, whose scan also covers VP37 and the test runner.

Options:
  -c, --cppcheck <path>       cppcheck executable or absolute path; default:
                              JaszczurHAL's pinned build (scripts/cppcheck.sh)
      --project <dir>         module directory to scan instead of src/ECU;
                              its misra/suppressions.txt applies when present
      --fail-paths <ere>      return non-zero when an active finding's path
                              matches this extended regular expression
  -o, --out <dir>             output directory for generated artifacts
  -q, --quiet                 suppress cppcheck "Checking ..." progress lines
      --rule-texts <file>     licensed local MISRA Appendix A text extract
      --addon-python <path>   Python interpreter for cppcheck addons
      --fail-on-findings      return non-zero when active MISRA findings exist
  -h, --help                  show this help text

Environment:
  CPPCHECK_BIN                default for --cppcheck
  CPPCHECK_ADDON_PYTHON       default for --addon-python
  MISRA_RULE_TEXTS            default for --rule-texts

Notes:
  - This runner does not vendor MISRA rule texts.
  - If rule texts are not provided, the addon still reports rule IDs, but
    severity split by Mandatory / Required / Advisory is unavailable.
EOF
}

json_escape() {
    local value="$1"
    value=${value//\\/\\\\}
    value=${value//\"/\\\"}
    printf '%s' "$value"
}

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
project_root=$(cd "$script_dir/.." && pwd)
suppressions_file="$script_dir/suppressions.txt"
extra_source_dirs=("../common/vp37" "../common/test_runner")
fail_paths=""
out_dir="$script_dir/.results"
addon_python="${CPPCHECK_ADDON_PYTHON:-python3}"
rule_texts="${MISRA_RULE_TEXTS:-}"
quiet=0
fail_on_findings=0
temp_addon_config=""
temp_hardware_dir=""
hal_root="$project_root/../JaszczurHAL"
hal_src="$hal_root/src"
# hal/core/hal_status.h and hal_array.h include jhbase headers.
hal_jhbase_include="$hal_root/third_party/jhbase/include"
cppcheck_bin="${CPPCHECK_BIN:-$hal_root/scripts/cppcheck.sh}"
hal_cppcheck_config="$hal_root/config/tooling/cppcheck-atomics.cfg"

while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--cppcheck)
            cppcheck_bin="$2"
            shift 2
            ;;
        -o|--out)
            out_dir="$2"
            shift 2
            ;;
        -q|--quiet)
            quiet=1
            shift
            ;;
        --rule-texts)
            rule_texts="$2"
            shift 2
            ;;
        --addon-python)
            addon_python="$2"
            shift 2
            ;;
        --fail-on-findings)
            fail_on_findings=1
            shift
            ;;
        --project)
            project_root=$(cd "$2" && pwd)
            extra_source_dirs=()
            if [[ -f "$project_root/misra/suppressions.txt" ]]; then
                suppressions_file="$project_root/misra/suppressions.txt"
            fi
            shift 2
            ;;
        --fail-paths)
            fail_paths="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [[ -z "$rule_texts" && -f "$script_dir/rule-texts.local.txt" ]]; then
    rule_texts="$script_dir/rule-texts.local.txt"
fi

if ! cppcheck_version=$("$cppcheck_bin" --version 2>&1); then
    echo "cppcheck is not usable: $cppcheck_bin" >&2
    echo "$cppcheck_version" >&2
    exit 2
fi

if ! command -v "$addon_python" >/dev/null 2>&1; then
    echo "Python interpreter for cppcheck addons not found: $addon_python" >&2
    exit 2
fi

if [[ -n "$rule_texts" && ! -f "$rule_texts" ]]; then
    echo "MISRA rule texts file not found: $rule_texts" >&2
    exit 2
fi

mkdir -p "$out_dir"

if [[ -n "$rule_texts" ]]; then
    temp_addon_config=$(mktemp "$out_dir/misra-addon.XXXXXX.json")
    escaped_rule_texts=$(json_escape "$rule_texts")
    cat > "$temp_addon_config" <<EOF
{"script":"misra.py","args":["--rule-texts=$escaped_rule_texts"]}
EOF
fi

cleanup() {
    if [[ -n "$temp_hardware_dir" && -d "$temp_hardware_dir" ]]; then
        rm -rf "$temp_hardware_dir"
    fi
    if [[ -n "$temp_addon_config" && -f "$temp_addon_config" ]]; then
        rm -f "$temp_addon_config"
    fi
}

trap cleanup EXIT

results_file="$out_dir/results.txt"
active_file="$out_dir/active-findings.txt"
rule_counts_file="$out_dir/rule-counts.txt"
summary_file="$out_dir/summary.txt"
count_file="$out_dir/error_count.txt"
severity_counts_file="$out_dir/severity-counts.txt"
suppressions_args=()

addon_arg="misra"
if [[ -n "$temp_addon_config" ]]; then
    addon_arg="$temp_addon_config"
fi

if grep -Eq '^[[:space:]]*[^#[:space:]]' "$suppressions_file"; then
    suppressions_args=(--suppressions-list="$suppressions_file")
fi

quiet_args=()
if [[ $quiet -eq 1 ]]; then
    quiet_args=(--quiet)
fi

include_args=(-I.)
library_args=()
if [[ -d "$hal_src" ]]; then
    if [[ ! -f "$hal_jhbase_include/jb/status.h" ]]; then
        echo "jhbase headers not found: $hal_jhbase_include (run src/common/scripts/ensure-jaszczurhal-dependencies.sh)" >&2
        exit 2
    fi
    include_args+=(-I"$hal_src" -I"$hal_src/utils" -I"$hal_jhbase_include")
    if [[ ! -f "$hal_cppcheck_config" ]]; then
        echo "JaszczurHAL cppcheck atomic model not found: $hal_cppcheck_config" >&2
        exit 2
    fi
    library_args+=(--library="$hal_cppcheck_config")
fi

define_args=(
    -DUNIT_TEST
    -DSERIAL_7N1=2
    -DSERIAL_8N1=6
    -DHAL_COMPILER_IS_GNU_LIKE=1
    -DHAL_COMPILER_IS_MSVC=0
)

# The build system reads hal_project_config.h and turns its HAL_ENABLE_* lines
# into -D flags, while HAL headers pull the same file in through an
# __has_include hook. cppcheck resolves neither, so without a forced include
# every opt-in module is invisible: HAL declarations disappear behind their
# #ifdef guards, calls to them are reported as implicit declarations, and the
# EEPROM layout guard in dtcManager.c fires and aborts that file.
project_config="$project_root/hal_project_config.h"
config_args=()
if [[ -f "$project_config" ]]; then
    config_args=(--include="$project_config")
else
    echo "Warning: $project_config not found; HAL feature flags stay invisible to the scan." >&2
fi

# The firmware build loads jh_hardware.h of the module's assembly before that
# configuration; the scan resolves the same header from device_tree.json. It
# is generated outside the project, so its macros never count as findings.
if [[ -f "$project_root/device_tree.json" ]]; then
    temp_hardware_dir=$(mktemp -d)
    hardware_root="$temp_hardware_dir/.build"
    # Several assemblies: the one the module's manifest selects by default.
    assembly_args=()
    manifest="$project_root/.vscode/jaszczurhal.project.json"
    if ! assembly=$(cmake "-DFIESTA_MANIFEST=$manifest" \
        -P "$script_dir/../../common/cmake/fiesta_hardware.cmake"); then
        echo "Cannot select the hardware assembly from $manifest." >&2
        exit 2
    fi
    if [[ -n "$assembly" ]]; then
        assembly_args=(--assembly "$assembly")
    fi
    if ! "$hal_root/scripts/jh" hardware resolve --root "$hal_root" \
        --config-dir "$project_root" "${assembly_args[@]}" --output-root "$hardware_root" \
        --output-dir "$hardware_root/hardware"; then
        echo "Hardware configuration of $project_root failed." >&2
        exit 2
    fi
    config_args=(--include="$hardware_root/hardware/jh_hardware.h" "${config_args[@]}")
fi

pushd "$project_root" >/dev/null

# Expand each directory here: cppcheck silently skips literal wildcard paths
# when other inputs exist. Reject an empty source directory instead.
source_paths=()
for directory in . "${extra_source_dirs[@]}"; do
    for source in "$directory"/*.c; do
        if [[ ! -f "$source" ]]; then
            echo "No C sources found in $directory" >&2
            exit 2
        fi
        source_paths+=("${source#./}")
    done
done

set +e
"$cppcheck_bin" \
    --addon="$addon_arg" \
    --addon-python="$addon_python" \
    --enable=warning,style,performance,portability,information \
    --std=c99 \
    --language=c \
    --inline-suppr \
    "${include_args[@]}" \
    "${library_args[@]}" \
    "${define_args[@]}" \
    "${config_args[@]}" \
    "${suppressions_args[@]}" \
    --suppress=missingInclude \
    --suppress=missingIncludeSystem \
    --suppress=unusedFunction \
    --suppress=knownConditionTrueFalse \
    --suppress=checkersReport \
    "${quiet_args[@]}" \
    "${source_paths[@]}" \
    2>&1 | tee "$results_file"
cppcheck_status=${PIPESTATUS[0]}
set -e

popd >/dev/null

if [[ $cppcheck_status -ne 0 ]]; then
    echo "cppcheck MISRA scan failed with exit code $cppcheck_status" >&2
    exit $cppcheck_status
fi

grep -E '\[misra-c2012-[0-9]+\.[0-9]+\]$' "$results_file" \
    | awk -v root_prefix="$project_root/" '
        {
            split($0, parts, ":");
            file = parts[1];
            if (file == "nofile") {
                next;
            }
            if (file ~ /^\//) {
                if (index(file, root_prefix) == 1) {
                    print;
                }
                next;
            }
            print;
        }
    ' > "$active_file" || true

if [[ -s "$active_file" ]]; then
    sed -n 's/.*\[\(misra-c2012-[0-9]\+\.[0-9]\+\)\]$/\1/p' "$active_file" \
        | sort \
        | uniq -c \
        | awk '{print $2 " " $1}' > "$rule_counts_file"
else
    : > "$rule_counts_file"
fi

severity_breakdown_available=0
if [[ -n "$rule_texts" ]]; then
    severity_breakdown_available=1
    {
        printf 'Mandatory %s\n' "$(grep -Ec 'Mandatory - .*\[misra-c2012-[0-9]+\.[0-9]+\]$' "$active_file" || true)"
        printf 'Required %s\n' "$(grep -Ec 'Required - .*\[misra-c2012-[0-9]+\.[0-9]+\]$' "$active_file" || true)"
        printf 'Advisory %s\n' "$(grep -Ec 'Advisory - .*\[misra-c2012-[0-9]+\.[0-9]+\]$' "$active_file" || true)"
    } > "$severity_counts_file"
else
    : > "$severity_counts_file"
fi

active_count=$(wc -l < "$active_file")
printf '%s\n' "$active_count" > "$count_file"

{
    echo "ECU MISRA screening summary"
    echo "Generated: $(date -u +'%Y-%m-%dT%H:%M:%SZ')"
    echo "Project root: $project_root"
    echo "Cppcheck: ${cppcheck_version%%$'\n'*}"
    echo "Output directory: $out_dir"
    if [[ ${#suppressions_args[@]} -gt 0 ]]; then
        echo "Suppressions file: $script_dir/suppressions.txt"
    else
        echo "Suppressions file: not used (no active entries)"
    fi
    if [[ -n "$rule_texts" ]]; then
        echo "Rule texts: $rule_texts"
    else
        echo "Rule texts: not configured"
    fi
    echo "Active MISRA findings: $active_count"
    if [[ $severity_breakdown_available -eq 1 ]]; then
        echo "Severity breakdown: available"
        cat "$severity_counts_file"
    else
        echo "Severity breakdown: unavailable without a licensed local MISRA rule-text extract"
    fi
    if [[ -s "$rule_counts_file" ]]; then
        echo "Findings by rule:"
        cat "$rule_counts_file"
    else
        echo "Findings by rule: none"
    fi
} > "$summary_file"

echo "Active MISRA findings: $active_count"
echo "Artifacts written to: $out_dir"

if [[ $fail_on_findings -eq 1 && $active_count -gt 0 ]]; then
    exit 1
fi

if [[ -n "$fail_paths" ]] && grep -Eq "$fail_paths" "$active_file"; then
    echo "Active findings inside the gated paths ($fail_paths):" >&2
    grep -E "$fail_paths" "$active_file" >&2
    exit 1
fi
