# Maintainer: Aaron Bockelie <aaronsb@gmail.com>
pkgname=obsbot-camera-control
pkgver=1.3.0
pkgrel=2
pkgdesc="GTK and command-line webcam controls for Linux"
arch=('x86_64')
url="https://github.com/aaronsb/${pkgname}"
license=('MIT')
depends=('glibc' 'gcc-libs' 'glib2' 'gtk4' 'libadwaita>=1.5' 'libyaml'
         'gstreamer' 'gst-plugins-base' 'gst-plugins-good' 'gst-plugin-gtk4' 'hicolor-icon-theme')
makedepends=('cmake' 'pkgconf')
optdepends=('v4l2loopback-dkms: Virtual camera output')
provides=('obsbot-control')
install=obsbot-camera-control.install

# Keep makepkg cleanup away from the checkout's own src directory.
: "${startdir:?makepkg must set startdir}"
if [[ $BUILDDIR -ef "$startdir" ]]; then
    BUILDDIR="$startdir/build-arch"
fi

# Build the local checkout. Keep CMake outputs in the makepkg build tree.
build() {
    : "${srcdir:?makepkg must set srcdir}"
    cmake -S "$startdir" -B "$srcdir/build" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$srcdir/build/bin"
    cmake --build "$srcdir/build"
}

package() {
    : "${pkgdir:?makepkg must set pkgdir}" "${srcdir:?makepkg must set srcdir}"
    DESTDIR="$pkgdir" cmake --install "$srcdir/build"
    cd "$startdir" || return 1
    install -Dm644 LICENSE "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
    install -Dm644 README.md "$pkgdir/usr/share/doc/$pkgname/README.md"
    install -Dm644 resources/modprobe.d/obsbot-virtual-camera.conf \
        "$pkgdir/usr/lib/modprobe.d/obsbot-virtual-camera.conf"
    install -Dm644 resources/systemd/obsbot-virtual-camera.service \
        "$pkgdir/usr/lib/systemd/system/obsbot-virtual-camera.service"
    install -Dm644 resources/udev/70-obsbot-meet-se-2.rules \
        "$pkgdir/usr/lib/udev/rules.d/70-obsbot-meet-se-2.rules"
}
