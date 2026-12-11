# Maintainer: tslight <tslight@pm.me>
pkgname=moonchild-git
_pkgname=moonchild
pkgver=0.1.r13.g8e1a905
pkgrel=1
pkgdesc='Suckless scrolling Wayland compositor'
arch=(x86_64)
url='https://github.com/tslight/moonchild'
license=(ISC)
depends=(glibc wlroots0.20 wayland libxkbcommon libinput pixman fcft libpng)
makedepends=(git libdrm wayland-protocols)
optdepends=(foot wmenu waylock wireplumber brightnessctl grim slurp
            wl-clipboard cliphist wlsunset swayidle)
provides=("$_pkgname")
conflicts=("$_pkgname")
source=("git+$url.git")
sha256sums=(SKIP)

pkgver() {
	cd "$_pkgname"
	printf '0.1.r%s.g%s' "$(git rev-list --count HEAD)" "$(git rev-parse --short HEAD)"
}

build() {
	make -C "$_pkgname" PREFIX=/usr
}

package() {
	make -C "$_pkgname" PREFIX=/usr DESTDIR="$pkgdir" install
	install -Dm644 "$_pkgname/LICENSE" "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
}
