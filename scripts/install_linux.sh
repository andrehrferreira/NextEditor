#!/usr/bin/env bash
# Builds NextEditor and installs it for the person who runs this, on Ubuntu 24.04. docs/linux.md says what goes where.
#
#     scripts/install_linux.sh [--yes]
#     scripts/install_linux.sh --uninstall
#
# Only the packages of the system need the administrator. All the rest stays in the home of the person.
set -euo pipefail

root="$(cd -- "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")/.." && pwd)"
zig_version=0.15.2
# From https://ziglang.org/download/index.json
zig_sha256=02aa270f183da276e5b5920b1dac44a63f1a49e55050ebde3aecc9eb82f93239
zig_name="zig-x86_64-linux-$zig_version"
packages=(pkg-config libglfw3-dev libgl-dev libx11-dev libxrandr-dev libcurl4-openssl-dev python3 git curl xz-utils zenity libnotify-bin)

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

yes=""
uninstall=""
for argument in "$@"; do
    case "$argument" in
        --yes) yes=1 ;;
        --uninstall) uninstall=1 ;;
        *) fail "Use: scripts/install_linux.sh [--yes] [--uninstall]" ;;
    esac
done

[[ -n "${HOME:-}" && "$HOME" = /* ]] || fail "HOME does not say where your folder is"
[[ "$EUID" -ne 0 || -z "${SUDO_USER:-}" ]] || fail "Run it without sudo: it installs for you, and asks for sudo only for the packages"

installed="$HOME/.local/share/nexteditor"
# Only a folder with this file is removed or replaced.
mark=".installed-by-install_linux"

is_ours() {
    [[ -d "$1" && ! -L "$1" && -f "$1/$mark" ]]
}

exists() {
    [[ -e "$1" || -L "$1" ]]
}

if [[ -n "$uninstall" ]]; then
    if ! exists "$installed"; then
        echo "NextEditor is not installed in $installed"
        exit 0
    fi
    is_ours "$installed" || fail "$installed was not installed by this script, so it stays"
    "$installed/nexteditor" --unregister || echo "The entry of the menu and the command next may have stayed" >&2
    rm -rf -- "$installed"
    echo "NextEditor was removed. Your settings stay in ${XDG_CONFIG_HOME:-$HOME/.config}/NextEditor"
    exit 0
fi

[[ "$(uname -m)" == x86_64 ]] || fail "This script builds for x86_64 only, and this computer is $(uname -m)"
if exists "$installed" && ! is_ours "$installed"; then
    fail "$installed was not installed by this script. Move it away first"
fi

# ─── The packages of the system ──────────────────────────────────────────────

missing=()
for package in "${packages[@]}"; do
    status="$(dpkg-query -W -f='${db:Status-Status}' "$package" 2>/dev/null || true)"
    [[ "$status" == *installed && "$status" != *not-installed* ]] || missing+=("$package")
done

if [[ ${#missing[@]} -gt 0 ]]; then
    command -v apt-get >/dev/null || fail "These packages are needed: ${missing[*]}"
    sudo=()
    [[ "$EUID" -eq 0 ]] || sudo=(sudo)
    echo "Some packages of the system are missing. These commands install them:"
    echo
    echo "    ${sudo[*]} apt-get update"
    echo "    ${sudo[*]} apt-get install ${missing[*]}"
    echo
    if [[ -z "$yes" ]]; then
        [[ -t 0 ]] || fail "Run them, or run this script again with --yes"
        read -r -p "Run them now? [y/N] " answer
        [[ "$answer" == [yY]* ]] || fail "Nothing was installed"
    fi
    "${sudo[@]}" apt-get update
    "${sudo[@]}" apt-get install ${yes:+-y} "${missing[@]}"
fi

# ─── Zig ─────────────────────────────────────────────────────────────────────

is_right_zig() {
    [[ -n "$1" ]] && [[ "$("$1" version 2>/dev/null || true)" == "$zig_version" ]]
}

stage=""
download=""
old=""
# What this script made on the way goes away, also when it fails.
clean() {
    # Stopped between the two renames, the one that was there comes back.
    [[ -z "$old" ]] || exists "$installed" || mv -- "$old" "$installed"
    [[ -z "$stage" ]] || rm -rf -- "$stage"
    [[ -z "$download" ]] || rm -rf -- "$download"
}
trap clean EXIT

zig=""
for candidate in "${ZIG:-}" "$(command -v zig || true)" "$root/.tools/$zig_name/zig"; do
    if is_right_zig "$candidate"; then
        zig="$candidate"
        break
    fi
done

if [[ -z "$zig" ]]; then
    echo "Downloading Zig $zig_version into $root/.tools"
    mkdir -p -- "$root/.tools"
    download="$(mktemp -d "$root/.tools/download.XXXXXX")"
    curl --fail --location --proto '=https' --output "$download/zig.tar.xz" "https://ziglang.org/download/$zig_version/$zig_name.tar.xz"
    echo "$zig_sha256  $download/zig.tar.xz" | sha256sum --check --quiet || fail "The download of Zig is not the expected file"
    tar -C "$download" -xJf "$download/zig.tar.xz"
    rm -rf -- "${root:?}/.tools/$zig_name"
    mv -- "$download/$zig_name" "$root/.tools/$zig_name"
    zig="$root/.tools/$zig_name/zig"
    is_right_zig "$zig" || fail "Zig $zig_version does not run on this computer"
fi

# ─── Build and put in place ──────────────────────────────────────────────────

# Beside the installed one, so that taking its place is only a rename.
mkdir -p -- "$(dirname -- "$installed")"
stage="$(mktemp -d "$installed.new.XXXXXX")"
echo "Building NextEditor"
(cd -- "$root" && "$zig" build --prefix "$stage" --summary failures) || fail "The build failed, and what was installed stays as it is"
[[ -x "$stage/bin/nexteditor" ]] || fail "The build made no program, and what was installed stays as it is"
chmod +x -- "$stage/bin/bin/next"
printf 'Installed by scripts/install_linux.sh, which may replace or remove this folder.\n' >"$stage/bin/$mark"

if exists "$installed"; then
    old="$stage/old"
    mv -- "$installed" "$old"
fi
if ! mv -- "$stage/bin" "$installed"; then
    [[ -z "$old" ]] || mv -- "$old" "$installed"
    fail "The new build could not be put in $installed"
fi

"$installed/nexteditor" --register || fail "NextEditor is in $installed, but the menu and the command next could not be written"

echo "NextEditor is in $installed"
case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) echo "$HOME/.local/bin is not in your PATH. Sign in again, or add it in ~/.profile, to use the command next" ;;
esac
