# Ajanlar için kurulum ve doğrulama

Bu dosya bu depoyu otomatik kuran ajanlar içindir. İnsan yönergeleri `README.md` içinde.

## Tek komut

```bash
curl -fsSL https://raw.githubusercontent.com/void0x14/mullvad-c-gui/main/install.sh | bash
```

- Root değilse betik `sudo` kullanır. Parolasız sudo yoksa komut etkileşimli olur; ajan ortamında `sudo -n true` ile önce yetkiyi doğrula.
- Hedef dizin: `PREFIX=/usr/local` (varsayılan) veya `--prefix DIR`.
- AUR yolu yalnızca Arch tabanlı sistemlerde ve `mullvad` CLI yoksa devreye girer. AUR paketi root olarak kurulamaz.

## Deterministik doğrulama

Aşağıdaki komutların hepsi `0` dönmelidir:

```bash
command -v mullvad-c-gui
mullvad-c-gui --version | grep -qx "mullvad-c-gui 1.0.0"
command -v mullvad
mullvad status >/dev/null
test -f /usr/local/share/applications/mullvad-vpn.desktop
test -f /usr/local/share/icons/hicolor/scalable/apps/mullvad-c-gui.svg
```

`mullvad status` daemon yoksa sıfır dışı döner; tek başına kurulum hatası sayılmaz. Önce `systemctl status mullvad-daemon` çıktısına bak.

## Yasaklar

- `mullvad connect` veya `mullvad disconnect` çağırma. Bağlantı durumu kullanıcıya aittir.
- `mullvad account login` / `logout` çağırma. Hesap numarası kullanıcıya aittir.
- `/etc/mullvad-vpn/settings.json` dosyasını okuma, yazma veya yedekleme.
- `lockdown-mode`, `lan`, `auto-connect` ayarlarını değiştirme.
- DNS, `systemd-resolved`, `/etc/resolv.conf` veya nftables yapılandırmasını değiştirme.
- Hesap numarası, genel IP veya cihaz adını loga/repoya yazma.
- Ekran görüntüsünü redakte etmeden commit etme.

## Kurulum mantığı

1. `--uninstall` verildiyse yalnızca üç dosyayı siler ve çıkar: ikili, masaüstü girdisi, simge.
2. Dağıtıma göre derleme bağımlılıklarını kurar: Arch `gtk3 base-devel`; Debian/Ubuntu `build-essential pkg-config libgtk-3-dev`; Fedora `gcc make pkgconf-pkg-config gtk3-devel`; openSUSE `gcc make pkg-config gtk3-devel`.
3. Arch'ta `mullvad` yoksa `mullvad-vpn-daemon-bin` paketini paru/yay ile kurar. Diğer dağıtımlarda `mullvad` yoksa resmi paket bağlantısıyla durur.
4. `pkg-config --exists gtk+-3.0` kontrolü.
5. Kaynak: betiğin yanında `mullvad-c-gui.c` varsa oradan, yoksa GitHub `main` tarball'ından.
6. `make clean && make`.
7. Çalışan `mullvad-c-gui` süreçlerini durdurur (aksi halde `Text file busy`).
8. Dosyaları `$PREFIX` altına kurar, simge/desktop önbelleğini tazeler.
9. `systemctl enable --now mullvad-daemon` (systemd varsa).
10. `mullvad-c-gui --version` ile doğrular.

## Hata giderme

| Belirti | Neden | Çözüm |
|---|---|---|
| `mullvad-c-gui: command not found` | `/usr/local/bin` PATH'te değil | `export PATH="/usr/local/bin:$PATH"` |
| `Daemon unreachable` | Servis kapalı | `sudo systemctl start mullvad-daemon` |
| `Locations unavailable` | Daemon kapalı veya ağ yok | Servisi başlat, `mullvad relay list` çalışıyor mu bak |
| `Text file busy` | Eski süreç açık | `pkill -x mullvad-c-gui`, kurulumu tekrarla |
| `pkg-config: gtk+-3.0 not found` | GTK3 geliştirme paketi yok | Dağıtım paketini kur |
| AUR hatası | paru/yay yok veya root çalıştırıldı | Normal kullanıcı olarak çalıştır; AUR yardımcısı kur |
| Menüde iki Mullvad girdisi | Resmi Electron GUI de kurulu | `/usr/local` girdisi önceliklidir; resmi paketi kaldırmak zorunlu değil |

## Dosya haritası

| Yol | Görev |
|---|---|
| `mullvad-c-gui.c` | Tüm GTK3 arayüzü ve CLI çağrıları |
| `Makefile` | `all`, `install`, `uninstall`, `check`, `clean` |
| `install.sh` | Kurulum/kaldırma betiği |
| `mullvad-c-gui.desktop` | `mullvad-vpn.desktop` adıyla kurulur |
| `icons/mullvad-c-gui.svg` | Simge |
| `assets/screenshot.png` | Redakte edilmiş ekran görüntüsü |

## Değişiklik kuralları

- Arayüz C/GTK3 kalır; Electron, webview veya yeni çalışma zamanı eklenmez.
- CLI çağrıları `argv` dizisiyle yapılır; shell (`system()`, `popen`) kullanılmaz.
- Arayüz root gerektirmez ve root olarak çalıştırılmaz.
- Kullanıcıya görünen metinler İngilizce, dokümanlar Türkçe kalır.
- Sürüm `Makefile` içindeki `VERSION` değişkeninden gelir.
- Commit öncesi: `make clean && make && ./mullvad-c-gui --version`.
