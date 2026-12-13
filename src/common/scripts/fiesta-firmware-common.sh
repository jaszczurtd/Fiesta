#!/usr/bin/env bash

# Module lists and fiesta_module_token_for() come from modules.json.
_FIESTA_FIRMWARE_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd) || return 1
# shellcheck source=src/common/scripts/fiesta-modules.sh
source "$_FIESTA_FIRMWARE_ROOT/src/common/scripts/fiesta-modules.sh"

fiesta_module_name() {
    basename "$1"
}

fiesta_truthy() {
    case "${1:-}" in
        1|true|TRUE|True|yes|YES|Yes|on|ON|On)
            return 0
            ;;
        *)
            return 1
            ;;
    esac
}

fiesta_firmware_tool() {
    local executable="${FIESTA_MODULE_TOOL:-}"
    if [[ -z "$executable" ]]; then
        executable=$(cmake -P "$_FIESTA_FIRMWARE_ROOT/scripts/fiesta_tool.cmake") || return 1
    fi
    "$executable" firmware "$@"
}

fiesta_cmake_bool() {
    if fiesta_truthy "${1:-0}"; then
        printf '%s\n' "ON"
    else
        printf '%s\n' "OFF"
    fi
}

fiesta_firmware_cmake_build_dir() {
    local project_dir="$1"
    printf '%s\n' "$project_dir/.build/cmake"
}

fiesta_cmake_cache_source_dir() {
    local cache_file="$1"

    [[ -f "$cache_file" ]] || return 1
    sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache_file" | head -n 1
}

fiesta_cmake_real_dir() {
    local dir="$1"

    (cd "$dir" 2>/dev/null && pwd -P)
}

fiesta_reset_stale_cmake_cache_if_needed() {
    local source_dir="$1"
    local build_dir="$2"
    local project_dir="$3"

    local cache_file cached_source source_real cached_real project_real build_real
    cache_file="$build_dir/CMakeCache.txt"

    [[ -f "$cache_file" ]] || return 0

    cached_source=$(fiesta_cmake_cache_source_dir "$cache_file" || true)
    [[ -n "$cached_source" ]] || return 0

    source_real=$(fiesta_cmake_real_dir "$source_dir") || return 1
    cached_real=$(fiesta_cmake_real_dir "$cached_source" || printf '%s\n' "$cached_source")

    if [[ "$cached_real" == "$source_real" ]]; then
        return 0
    fi

    project_real=$(fiesta_cmake_real_dir "$project_dir") || return 1
    mkdir -p "$build_dir"
    build_real=$(fiesta_cmake_real_dir "$build_dir") || return 1

    case "$build_real" in
        "$project_real"/*) ;;
        *)
            echo "refusing to reset CMake cache outside project: $build_real" >&2
            return 1
            ;;
    esac

    echo "stale CMake cache in $build_dir points to $cached_source; resetting it" >&2
    rm -f "$cache_file"
    rm -rf "$build_dir/CMakeFiles"
}

fiesta_run_compile() {
    local project_dir="$1"
    local mode="$2"
    local sketch_dir="${3:-$1}"
    local include_werror="${4:-0}"
    local include_warnings="${5:-0}"
    local verbose="${6:-0}"
    local port="${7:-}"

    local jh_entry action

    # Native builds always enable warnings-as-errors. Keep the legacy function
    # signature so bootstrap callers remain source-compatible.
    : "$sketch_dir" "$include_werror" "$include_warnings" "$verbose"

    jh_entry="$project_dir/../JaszczurHAL/vscode/entry/jh-vscode"
    if [[ ! -x "$jh_entry" ]]; then
        echo "JaszczurHAL VS Code entry not found: $jh_entry" >&2
        return 1
    fi

    case "$mode" in
        build)                action="build" ;;
        debug)                action="build-debug" ;;
        upload)               action="upload" ;;
        compilation-database) action="refresh-intellisense" ;;
        *)                    return 2 ;;
    esac

    if [[ "$mode" == "upload" && -n "$port" ]]; then
        "$jh_entry" "$action" --project "$project_dir" --port "$port"
    else
        "$jh_entry" "$action" --project "$project_dir"
    fi
}

# Prints the UF2 of the module's selected assembly, as jh-vscode reports it;
# a device tree build writes it below .build/<target>/<assembly>.
fiesta_find_uf2_artifact() {
    local project_dir="$1"
    local jh_entry="$project_dir/../JaszczurHAL/vscode/entry/jh-vscode"

    [[ -x "$jh_entry" ]] || return 1
    "$jh_entry" config-dump --json --project "$project_dir" 2>/dev/null \
        | fiesta_firmware_tool uf2
}

fiesta_manifest_path_for_uf2() {
    local uf2_path="$1"

    case "$uf2_path" in
        *.uf2)
            printf '%s\n' "${uf2_path%.uf2}.manifest.json"
            ;;
        *)
            printf '%s.manifest.json\n' "$uf2_path"
            ;;
    esac
}

fiesta_now_build_id() {
    date '+%Y-%m-%d %H:%M:%S'
}

fiesta_generate_manifest() {
    local project_dir="$1" uf2_path="$2" manifest_path="${3:-}"
    local module_name module_token

    module_name=$(fiesta_module_name "$project_dir")
    module_token=$(fiesta_module_token_for "$module_name") || return 1
    if [[ -z "$manifest_path" ]]; then
        manifest_path=$(fiesta_manifest_path_for_uf2 "$uf2_path")
    fi
    fiesta_firmware_tool write "$manifest_path" "$uf2_path" "$module_token" \
        "$project_dir/config.h" "0.1.0" "$(fiesta_now_build_id)" || return
    printf '%s\n' "$manifest_path"
}

fiesta_verify_manifest() {
    local project_dir="$1" manifest_path="$2" uf2_path="$3"
    local module_name module_token

    module_name=$(fiesta_module_name "$project_dir")
    module_token=$(fiesta_module_token_for "$module_name") || return 1
    fiesta_firmware_tool verify "$manifest_path" "$uf2_path" "$module_token"
}

fiesta_prepare_manifest_for_uf2() {
    local project_dir="$1"
    local uf2_path="$2"
    local manifest_path="${3:-}"

    if [[ -z "$manifest_path" ]]; then
        manifest_path=$(fiesta_manifest_path_for_uf2 "$uf2_path")
    fi

    fiesta_generate_manifest "$project_dir" "$uf2_path" "$manifest_path" >/dev/null || return
    fiesta_verify_manifest "$project_dir" "$manifest_path" "$uf2_path" || return
    printf '%s\n' "$manifest_path"
}
