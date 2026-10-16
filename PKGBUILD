# Maintainer: zatr554 <zatr554@example.com>
pkgname=bmatrix
pkgver=1.2.0
pkgrel=1
pkgdesc="A matrix rain terminal effect with smooth fading trails, white heads, and truecolor support"
arch=('x86_64' 'i686' 'armv7h' 'aarch64')
url="https://github.com/zatr554/bmatrix"
license=('MIT')
depends=('glibc')
makedepends=('gcc' 'make')
source=("$pkgname-$pkgver.tar.gz::$url/archive/refs/tags/v$pkgver.tar.gz")
sha256sums=('SKIP')

build() {
    cd "$pkgname-$pkgver"
    make
}

package() {
    cd "$pkgname-$pkgver"
    make DESTDIR="$pkgdir" PREFIX=/usr install
    install -Dm644 LICENSE "$pkgdir/usr/share/licenses/$pkgname/LICENSE"
    install -Dm644 README.md "$pkgdir/usr/share/doc/$pkgname/README.md"
}
