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
         foot fuzzel waylock wireplumber brightnessctl grim slurp
         wl-clipboard cliphist wlsunset swayidle ttf-dejavu ttf-dejavu-nerd)
makedepends=(git libdrm wayland-protocols)
optdepends=('emacs: editor binding (MOD+e)'
            'librewolf: browser binding (MOD+w)')
provides=("$_pkgname")
conflicts=("$_pkgname")
options=(!debug)
source=("git+$url.git")
sha256sums=(SKIP)

# a version per commit, so pacman -Syu sees each one as an update.
# 0.1.rN sorts after the old fixed 0.1, so installed copies upgrade too.
pkgver() {
	cd "$_pkgname"
	printf '0.1.r%s.%s' "$(git rev-list --count HEAD)" "$(git rev-parse --short=7 HEAD)"
}

build() {
	make -C "$_pkgname" PREFIX=/usr
}

package() {
	make -C "$_pkgname" PREFIX=/usr DESTDIR="$pkgdir" install
	install -Dm644 "$_pkgname/LICENSE" "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
}
