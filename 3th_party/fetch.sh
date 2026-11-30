#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
CONFIG="$ROOT_DIR/project.toml"
FORCE="${1:-}"

log() { printf '==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

config_value() {
    local section="$1"
    local key="$2"
    awk -v section="$section" -v key="$key" '
        /^[[:space:]]*\[/ {
            name = $0
            gsub(/^[[:space:]]*\[/, "", name)
            gsub(/\][[:space:]]*$/, "", name)
            in_section = (name == section)
            next
        }
        in_section && $0 ~ ("^[[:space:]]*" key "[[:space:]]*=") {
            line = $0
            sub(/^[^=]*=[[:space:]]*/, "", line)
            sub(/[[:space:]]*$/, "", line)
            gsub(/^"|"$/, "", line)
            print line
            exit
        }
    ' "$CONFIG"
}

[ -f "$CONFIG" ] || die "missing config file: $CONFIG"
command -v git >/dev/null 2>&1 || die "git is required"
command -v cmake >/dev/null 2>&1 || die "cmake is required (Debian/Ubuntu: sudo apt install cmake)"

JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"

resolve_latest() {
    local repo="$1"
    local pattern="$2"
    git ls-remote --tags --refs "$repo" \
        | sed -n 's#.*refs/tags/##p' \
        | grep -E "$pattern" \
        | sort -V \
        | tail -n 1
}

while IFS= read -r name; do
    [ -n "$name" ] || continue

    case "$name" in
        libssh)
            tag_pattern='^libssh-[0-9]+\.[0-9]+\.[0-9]+$'
            lib_rel='lib/libssh.a'
            install_hint='sudo apt install cmake libssl-dev'
            cmake_args=(
                -DBUILD_SHARED_LIBS=OFF
                -DWITH_EXAMPLES=OFF
                -DWITH_GSSAPI=OFF
                -DWITH_PCAP=OFF
                -DWITH_NACL=OFF
                -DWITH_ZLIB=OFF
                -DWITH_SERVER=OFF
            )
            ;;
        json-c)
            tag_pattern='^json-c-[0-9]+\.[0-9]+(-[0-9]+)?$'
            lib_rel='lib/libjson-c.a'
            install_hint='sudo apt install cmake'
            cmake_args=(
                -DBUILD_SHARED_LIBS=OFF
                -DBUILD_TESTING=OFF
                -DBUILD_APPS=OFF
                -DDISABLE_EXTRA_LIBS=ON
            )
            ;;
        *)
            die "unsupported dependency '$name' in $CONFIG"
            ;;
    esac

    repo="$(config_value "$name" repo)"
    tag="$(config_value "$name" tag)"

    [ -n "$repo" ] || die "$name: missing 'repo' in $CONFIG"
    [ -n "$tag" ] || die "$name: missing 'tag' in $CONFIG"

    if [ "$tag" = "latest" ]; then
        log "$name: resolving latest tag"
        tag="$(resolve_latest "$repo" "$tag_pattern")" || true
        [ -n "$tag" ] || die "$name: could not resolve latest tag"
    fi

    log "$name: tag $tag"

    work="$SCRIPT_DIR/$name"
    src="$work/src"
    build="$work/build"
    stamp="$work/.tag"

    if [ "$FORCE" != "--force" ] \
        && [ -f "$stamp" ] \
        && [ "$(cat "$stamp")" = "$tag" ] \
        && [ -f "$work/$lib_rel" ]; then
        log "$name: already built ($work/$lib_rel)"
        continue
    fi

    rm -rf "$work"
    mkdir -p "$src" "$build"

    log "$name: downloading $tag"
    git -C "$src" init -q
    git -C "$src" remote add origin "$repo"
    git -C "$src" fetch --depth 1 origin "refs/tags/$tag:refs/tags/$tag"
    git -C "$src" -c advice.detachedHead=false checkout -q "refs/tags/$tag"

    log "$name: configuring"
    cmake -S "$src" -B "$build" \
        -DCMAKE_BUILD_TYPE=Release \
        "-DCMAKE_INSTALL_PREFIX=$work" \
        "${cmake_args[@]}" \
        || die "$name: cmake configure failed ($install_hint)"

    log "$name: building"
    cmake --build "$build" --parallel "$JOBS" || die "$name: build failed"

    log "$name: installing"
    cmake --install "$build" || die "$name: install failed"

    printf '%s\n' "$tag" > "$stamp"
    log "$name: done ($work/include, $work/lib)"
done < <(sed -nE 's/^\[([^]]+)\]$/\1/p' "$CONFIG")
