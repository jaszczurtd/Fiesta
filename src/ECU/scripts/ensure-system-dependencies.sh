#!/usr/bin/env bash
set -euo pipefail

FIESTA_APT_PACKAGES=(
    git build-essential cmake ninja-build python3 curl ca-certificates perl
    gcc-arm-none-eabi libstdc++-arm-none-eabi-newlib
    libusb-1.0-0-dev pkg-config
    libgtk-4-dev dpkg-dev libshumate-dev xvfb xauth locales
    clang-format clang-tidy clang-tools valgrind default-jre-headless
)

# The lists in the repository's scripts/ directory. Builtins only: callers may
# run without PATH.
if [[ "${BASH_SOURCE[0]}" == */* ]]; then
    FIESTA_LISTS_DIR="$(cd "${BASH_SOURCE[0]%/*}" && pwd)"
else
    FIESTA_LISTS_DIR="$PWD"
fi
FIESTA_LISTS_DIR="${FIESTA_LISTS_DIR}/../../../scripts"

# The locales the GUI tests need, one per line; CI and the SerialConfigurator
# tests read the same file.
FIESTA_TEST_LOCALES_FILE="${FIESTA_LISTS_DIR}/test-locales.txt"

# The browsers the VP37 viewer test accepts, one per line; the viewer CMake
# reads the same file. Any of them in PATH is enough; without one the setup
# installs this package, which provides the listed `chromium`.
FIESTA_TEST_BROWSERS_FILE="${FIESTA_LISTS_DIR}/test-browsers.txt"
FIESTA_TEST_BROWSER_PACKAGE='chromium'

# Debian's locale-gen, Raspberry Pi OS included, ignores its arguments and
# builds only the locales this file enables; Ubuntu's builds its arguments.
# Tests point it at a fixture.
FIESTA_LOCALE_GEN_CONFIG="${FIESTA_LOCALE_GEN_CONFIG:-/etc/locale.gen}"

dependency_info() {
    printf '[INFO] %s\n' "$*"
}

dependency_ok() {
    printf '[OK] %s\n' "$*"
}

dependency_error() {
    printf '[ERROR] %s\n' "$*" >&2
}

list_missing_system_packages() {
    MISSING_SYSTEM_PACKAGES=()
    local package status

    if ! command -v dpkg-query >/dev/null 2>&1; then
        dependency_error 'dpkg-query is required on Debian-like hosts.'
        return 1
    fi

    for package in "${FIESTA_APT_PACKAGES[@]}"; do
        status="$(dpkg-query -W -f='${Status}' "$package" 2>/dev/null || true)"
        if [[ "$status" != 'install ok installed' ]]; then
            MISSING_SYSTEM_PACKAGES+=("$package")
        fi
    done

    status=0
    test_browser_available || status=$?
    case "$status" in
        0) ;;
        1) MISSING_SYSTEM_PACKAGES+=("$FIESTA_TEST_BROWSER_PACKAGE") ;;
        *) return 1 ;;
    esac
}

# Returns 0 when PATH provides a browser the viewer test accepts, 1 when it
# does not, and 2 when the list cannot be read.
test_browser_available() {
    local browser
    local -a browsers=()
    if ! mapfile -t browsers < "$FIESTA_TEST_BROWSERS_FILE" ||
        [[ ${#browsers[@]} -eq 0 ]]; then
        dependency_error "No test browsers in $FIESTA_TEST_BROWSERS_FILE"
        return 2
    fi
    for browser in "${browsers[@]}"; do
        if command -v "$browser" >/dev/null 2>&1; then
            return 0
        fi
    done
    return 1
}

run_dependency_command_as_root() {
    local non_interactive="$1"
    shift

    if [[ $EUID -eq 0 ]]; then
        "$@"
        return
    fi

    if ! command -v sudo >/dev/null 2>&1; then
        dependency_error "sudo is required to install: ${MISSING_SYSTEM_PACKAGES[*]}"
        return 1
    fi

    if [[ "$non_interactive" == '1' ]]; then
        if ! sudo -n true >/dev/null 2>&1; then
            dependency_error 'Unattended package installation requires passwordless sudo.'
            dependency_error "Missing packages: ${MISSING_SYSTEM_PACKAGES[*]}"
            return 1
        fi
        sudo -n "$@"
        return
    fi

    sudo "$@"
}

# Prints the listed locales the system does not provide.
missing_test_locales() {
    local installed name key
    local -a missing=()
    installed=$(locale -a) || return 1
    # glibc lists en_US.UTF-8 as en_US.utf8.
    installed=$'\n'"${installed,,}"$'\n'
    installed=${installed//-/}
    for name in "$@"; do
        key=${name,,}
        [[ "$installed" == *$'\n'"${key//-/}"$'\n'* ]] || missing+=("$name")
    done
    printf '%s\n' "${missing[*]}"
}

# Only the write to locale.gen needs elevated privileges. Run the project
# script as the caller, including when locale-gen will run under sudo.
enable_test_locales() {
    local non_interactive="$1" prepared joined result=0
    shift
    [[ -f "$FIESTA_LOCALE_GEN_CONFIG" ]] || return 0
    prepared=$(mktemp) || return 1
    # Keep the caller's EXIT trap intact, including in the bootstrap tests.
    printf -v joined '%s;' "$@"
    cmake "-Dconfig=$FIESTA_LOCALE_GEN_CONFIG" "-Doutput=$prepared" "-Dlocales=${joined%;}" \
        -P "$FIESTA_LISTS_DIR/fiesta_locales.cmake" || result=$?
    if [[ $result == 0 && -s "$prepared" ]]; then
        run_dependency_command_as_root "$non_interactive" tee -- "$FIESTA_LOCALE_GEN_CONFIG" \
            < "$prepared" >/dev/null || result=$?
    fi
    rm -f -- "$prepared" || return 1
    return "$result"
}

ensure_test_locales() {
    local mode="$1" non_interactive="$2" missing
    local -a locales=()
    if ! mapfile -t locales < "$FIESTA_TEST_LOCALES_FILE" ||
        [[ ${#locales[@]} -eq 0 ]]; then
        dependency_error "No test locales in $FIESTA_TEST_LOCALES_FILE"
        return 1
    fi
    missing=$(missing_test_locales "${locales[@]}") || return 1
    if [[ -z "$missing" ]]; then
        return 0
    fi
    if [[ "$mode" == 'check' ]]; then
        dependency_error "Missing GUI test locales: $missing"
        return 1
    fi
    if ! enable_test_locales "$non_interactive" "${locales[@]}"; then
        dependency_error "Could not enable the GUI test locales in $FIESTA_LOCALE_GEN_CONFIG"
        return 1
    fi
    run_dependency_command_as_root "$non_interactive" locale-gen "${locales[@]}" || return 1
    # Some locale-gen versions ignore their arguments and still succeed.
    missing=$(missing_test_locales "${locales[@]}") || return 1
    if [[ -n "$missing" ]]; then
        dependency_error "locale-gen did not provide the GUI test locales: $missing"
        return 1
    fi
}

ensure_system_dependencies() {
    local mode='install'
    local non_interactive='0'

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --check)
                mode='check'
                ;;
            --install)
                mode='install'
                ;;
            --non-interactive)
                non_interactive='1'
                ;;
            --print-packages)
                printf '%s\n' "${FIESTA_APT_PACKAGES[@]}"
                return 0
                ;;
            *)
                dependency_error "Unknown option: $1"
                return 2
                ;;
        esac
        shift
    done

    # Explicit returns: callers in a condition run without errexit.
    list_missing_system_packages || return 1
    if [[ ${#MISSING_SYSTEM_PACKAGES[@]} -eq 0 ]]; then
        dependency_ok 'All required system packages are installed.'
        ensure_test_locales "$mode" "$non_interactive"
        return
    fi

    if [[ "$mode" == 'check' ]]; then
        dependency_error "Missing system packages: ${MISSING_SYSTEM_PACKAGES[*]}"
        return 1
    fi

    dependency_info "Installing system packages: ${MISSING_SYSTEM_PACKAGES[*]}"
    run_dependency_command_as_root "$non_interactive" apt-get update
    run_dependency_command_as_root "$non_interactive" \
        apt-get install -y --no-install-recommends "${MISSING_SYSTEM_PACKAGES[@]}"

    list_missing_system_packages || return 1
    if [[ ${#MISSING_SYSTEM_PACKAGES[@]} -ne 0 ]]; then
        dependency_error "Packages remain missing after apt: ${MISSING_SYSTEM_PACKAGES[*]}"
        return 1
    fi
    dependency_ok 'Required system packages are installed.'
    ensure_test_locales "$mode" "$non_interactive"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    ensure_system_dependencies "$@"
fi
