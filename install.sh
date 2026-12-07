#!/usr/bin/env bash
# mullvad-c-gui kurucusu / kaldiricisi.
# Resmi Mullvad daemonunu ve CLI'sini kullanir; arayuzu /usr/local altina kurar.
set -euo pipefail

REPO="void0x14/mullvad-c-gui"
TARBALL="https://github.com/${REPO}/archive/refs/heads/main.tar.gz"
PREFIX="${PREFIX:-/usr/local}"
ACTION="install"

log()  { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m==>\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m==>\033[0m %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
mullvad-c-gui kurucusu

Kullanim:
  install.sh [SECENEK]

Secenekler:
  --prefix DIR   Kurulum kok dizini (varsayilan: /usr/local)
  --uninstall    Arayuzu kaldir (daemon, hesap ve ayarlar korunur)
  -h, --help     Bu yardimi goster

Ornekler:
  curl -fsSL https://raw.githubusercontent.com/void0x14/mullvad-c-gui/main/install.sh | bash
  ./install.sh --prefix "$HOME/.local"
  ./install.sh --uninstall
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --uninstall) ACTION="uninstall" ;;
    --prefix)
      shift
      [ "$#" -gt 0 ] || die "--prefix bir dizin ister."
      PREFIX="$1"
      ;;
    --prefix=*) PREFIX="${1#*=}" ;;
    -h|--help) usage; exit 0 ;;
    *) die "Bilinmeyen secenek: $1" ;;
  esac
  shift
done

PREFIX="${PREFIX%/}"
[ -n "$PREFIX" ] || PREFIX="/"
BIN="$PREFIX/bin/mullvad-c-gui"
DESKTOP="$PREFIX/share/applications/mullvad-vpn.desktop"
ICON="$PREFIX/share/icons/hicolor/scalable/apps/mullvad-c-gui.svg"

if [ "$(id -u)" -eq 0 ]; then
  SUDO=()
else
  command -v sudo >/dev/null 2>&1 || die "Root degilsin ve sudo yok. Betigi root olarak calistir."
  SUDO=(sudo)
fi

run_root() {
  if [ "${#SUDO[@]}" -eq 0 ]; then
    "$@"
  else
    "${SUDO[@]}" "$@"
  fi
}

refresh_caches() {
  if command -v gtk-update-icon-cache >/dev/null 2>&1 && [ -d "$PREFIX/share/icons/hicolor" ]; then
    run_root gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" 2>/dev/null || true
  fi
  if command -v update-desktop-database >/dev/null 2>&1 && [ -d "$PREFIX/share/applications" ]; then
    run_root update-desktop-database -q "$PREFIX/share/applications" 2>/dev/null || true
  fi
}

OS_ID=""
OS_LIKE=""
if [ -r /etc/os-release ]; then
  # shellcheck disable=SC1091
  . /etc/os-release
  OS_ID="${ID:-}"
  OS_LIKE="${ID_LIKE:-}"
fi

install_daemon_arch() {
  local helper=""
  for h in paru yay; do
    if command -v "$h" >/dev/null 2>&1; then
      helper="$h"
      break
    fi
  done
  [ -n "$helper" ] || die "AUR yardimcisi (paru/yay) yok. mullvad-vpn-daemon-bin paketini elle kur veya bir AUR yardimcisi kur."
  if [ "$(id -u)" -eq 0 ]; then
    if [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != "root" ]; then
      log "AUR paketi $SUDO_USER kullanicisi olarak kuruluyor..."
      sudo -u "$SUDO_USER" "$helper" -S --needed --noconfirm mullvad-vpn-daemon-bin
    else
      die "AUR paketi root olarak kurulamaz. Betigi normal kullanici olarak calistir."
    fi
  else
    log "Resmi daemon kuruluyor: mullvad-vpn-daemon-bin"
    "$helper" -S --needed --noconfirm mullvad-vpn-daemon-bin
  fi
}

if [ "$ACTION" = "uninstall" ]; then
  log "Arayuz kaldiriliyor: $BIN"
  pkill -x mullvad-c-gui 2>/dev/null || true
  run_root rm -f "$BIN" "$DESKTOP" "$ICON"
  refresh_caches
  log "Kaldirildi. mullvad-daemon, hesap oturumu ve ayarlar korundu."
  exit 0
fi

need_build_deps() {
  ! command -v cc >/dev/null 2>&1 ||
    ! command -v make >/dev/null 2>&1 ||
    ! command -v pkg-config >/dev/null 2>&1 ||
    ! pkg-config --exists gtk+-3.0 2>/dev/null
}

if need_build_deps; then
case " ${OS_ID} ${OS_LIKE} " in
  *" arch "*)
    if command -v pacman >/dev/null 2>&1; then
      log "Derleme bagimliliklari kuruluyor: gtk3, base-devel"
      run_root pacman -S --needed --noconfirm gtk3 base-devel
    fi
    ;;
  *" debian "*|*" ubuntu "*)
    if command -v apt-get >/dev/null 2>&1; then
      log "Derleme bagimliliklari kuruluyor: build-essential, pkg-config, libgtk-3-dev"
      run_root env DEBIAN_FRONTEND=noninteractive apt-get update
      run_root env DEBIAN_FRONTEND=noninteractive apt-get install -y build-essential pkg-config libgtk-3-dev
    fi
    ;;
  *" fedora "*)
    if command -v dnf >/dev/null 2>&1; then
      log "Derleme bagimliliklari kuruluyor: gcc, make, gtk3-devel"
      run_root dnf install -y gcc make pkgconf-pkg-config gtk3-devel
    fi
    ;;
  *" suse "*|*" opensuse "*)
    if command -v zypper >/dev/null 2>&1; then
      log "Derleme bagimliliklari kuruluyor: gcc, make, gtk3-devel"
      run_root zypper --non-interactive install gcc make pkg-config gtk3-devel
    fi
    ;;
  *)
    warn "Bilinmeyen dagitim; derleme bagimliliklari kontrol edilecek."
    ;;
esac
else
  log "Derleme bagimliliklari zaten kurulu."
fi

if ! command -v mullvad >/dev/null 2>&1; then
  case " ${OS_ID} ${OS_LIKE} " in
    *" arch "*) install_daemon_arch ;;
    *) die "mullvad CLI bulunamadi. Once resmi Mullvad paketini kur: https://mullvad.net/tr/download/vpn/linux  Sonra bu betigi tekrar calistir." ;;
  esac
fi
command -v mullvad >/dev/null 2>&1 || die "mullvad CLI hala bulunamadi."

command -v cc >/dev/null 2>&1 || die "C derleyicisi (cc) bulunamadi."
command -v make >/dev/null 2>&1 || die "make bulunamadi."
command -v pkg-config >/dev/null 2>&1 || die "pkg-config bulunamadi."
pkg-config --exists gtk+-3.0 || die "GTK3 gelistirme paketi bulunamadi (pkg-config gtk+-3.0)."

SCRIPT_PATH="${BASH_SOURCE[0]:-}"
SRC=""
if [ -n "$SCRIPT_PATH" ] && [ -f "$SCRIPT_PATH" ]; then
  CANDIDATE="$(cd "$(dirname "$SCRIPT_PATH")" && pwd)"
  if [ -f "$CANDIDATE/mullvad-c-gui.c" ]; then
    SRC="$CANDIDATE"
  fi
fi

TMP_DIR=""
if [ -z "$SRC" ]; then
  command -v curl >/dev/null 2>&1 || die "Kaynak indirmek icin curl gerekli."
  command -v tar >/dev/null 2>&1 || die "Kaynak acmak icin tar gerekli."
  TMP_DIR="$(mktemp -d)"
  trap 'rm -rf "$TMP_DIR"' EXIT
  log "Kaynak indiriliyor..."
  curl -fsSL "$TARBALL" | tar -xz -C "$TMP_DIR"
  SRC="$TMP_DIR/mullvad-c-gui-main"
  [ -f "$SRC/mullvad-c-gui.c" ] || die "Indirilen arsivde mullvad-c-gui.c yok."
fi

log "Derleniyor..."
make -C "$SRC" clean >/dev/null
make -C "$SRC"

if pgrep -x mullvad-c-gui >/dev/null 2>&1; then
  log "Calisan arayuz kapatiliyor..."
  pkill -x mullvad-c-gui 2>/dev/null || true
  sleep 1
fi

run_root install -Dm755 "$SRC/mullvad-c-gui" "$BIN"
DESKTOP_TMP="$(mktemp)"
sed "s|^Exec=.*|Exec=$BIN|" "$SRC/mullvad-c-gui.desktop" > "$DESKTOP_TMP"
run_root install -Dm644 "$DESKTOP_TMP" "$DESKTOP"
rm -f "$DESKTOP_TMP"
run_root install -Dm644 "$SRC/icons/mullvad-c-gui.svg" "$ICON"
refresh_caches

if command -v systemctl >/dev/null 2>&1; then
  if run_root systemctl enable --now mullvad-daemon >/dev/null 2>&1; then
    log "mullvad-daemon calisiyor ve acilista baslayacak."
  elif mullvad status >/dev/null 2>&1; then
    log "mullvad-daemon zaten calisiyor."
  else
    warn "mullvad-daemon baslatilamadi. Kontrol: systemctl status mullvad-daemon"
  fi
fi

"$BIN" --version >/dev/null 2>&1 || die "Kurulum dogrulanamadi: $BIN calismiyor."
log "Kuruldu: $("$BIN" --version)"
log "Baslatmak icin: mullvad-c-gui  (veya menuden Mullvad VPN)"
if command -v mullvad >/dev/null 2>&1 && ! mullvad status >/dev/null 2>&1; then
  warn "mullvad CLI daemon'a ulasamiyor. sudo systemctl start mullvad-daemon dene."
fi
