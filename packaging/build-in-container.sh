#!/bin/sh
# Build, test, package and smoke-test inside a distribution container.
# Used by .github/workflows/packages.yml; also runs locally:
#
#   podman run --rm -v "$PWD":/src:ro -v "$PWD/dist":/out debian:13 \
#       sh /src/packaging/build-in-container.sh deb
#   podman run --rm -v "$PWD":/src:ro -v "$PWD/dist":/out fedora:43 \
#       sh /src/packaging/build-in-container.sh rpm
#
# $1 = deb | rpm.  Source tree at $SRC (default /src), packages go to $OUT
# (default /out).
set -eu

kind=$1
SRC=${SRC:-/src}
OUT=${OUT:-/out}

case "$kind" in
deb)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -q
    apt-get install -y -q --no-install-recommends \
        g++ cmake make file dpkg-dev \
        qt6-base-dev liblayershellqtinterface-dev
    generator=DEB
    ;;
rpm)
    dnf install -y -q gcc-c++ cmake make rpm-build \
        qt6-qtbase-devel layer-shell-qt-devel
    generator=RPM
    ;;
*)
    echo "usage: $0 deb|rpm" >&2
    exit 2
    ;;
esac

build=$(mktemp -d)
cmake -S "$SRC" -B "$build" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$build" -j"$(nproc)"
ctest --test-dir "$build" --output-on-failure
(cd "$build" && cpack -G "$generator")

mkdir -p "$OUT"
cp "$build"/*."$kind" "$OUT"/

# Smoke test: the package installs with its dependencies resolved by the
# package manager, and both programs start.
case "$kind" in
deb) apt-get install -y -q "$build"/*.deb ;;
rpm) dnf install -y -q "$build"/*.rpm ;;
esac
spotlightd --version
QT_QPA_PLATFORM=offscreen spotlight-overlay --version
QT_QPA_PLATFORM=offscreen spotlight-settings --version
# the launcher entry for the settings window
grep -q '^Exec=/usr/bin/spotlight-settings$' /usr/share/applications/spotlight-settings.desktop
test -f /usr/lib/udev/rules.d/70-spotlight.rules
test -f /usr/share/systemd/user/spotlightd.service
grep -q '^ExecStart=/usr/bin/spotlightd --exit-on-unplug$' /usr/share/systemd/user/spotlightd.service
grep -q 'SYSTEMD_USER_WANTS' /usr/lib/udev/rules.d/70-spotlight.rules
echo "packages:"; ls -l "$OUT"
