# Maintainer: tslight <tslight@pm.me>
pkgname=moonchild-git
_pkgname=moonchild
pkgver=0.1
pkgrel=1
pkgdesc='Suckless scrolling Wayland compositor'
arch=(x86_64)
url='https://github.com/tslight/moonchild'
license=(ISC)
depends=(glibc wlroots0.20 wayland libxkbcommon libinput pixman fcft libpng
         foot wmenu waylock wireplumber brightnessctl grim slurp
         wl-clipboard cliphist wlsunset swayidle ttf-dejavu ttf-dejavu-nerd)
makedepends=(git libdrm wayland-protocols)
optdepends=('emacs: editor binding (MOD+e)'
            'librewolf: browser binding (MOD+w)')
provides=("$_pkgname")
conflicts=("$_pkgname")
options=(!debug)
source=("git+$url.git")
sha256sums=(SKIP)

build() {
	make -C "$_pkgname" PREFIX=/usr
}

package() {
	make -C "$_pkgname" PREFIX=/usr DESTDIR="$pkgdir" install
	install -Dm644 "$_pkgname/LICENSE" "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
}
