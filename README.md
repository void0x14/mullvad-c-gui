# Mullvad C/GTK3 GUI

Mullvad VPN için C ve GTK3 ile yazılmış hafif bir masaüstü arayüzü. Tüneli, DNS'i ve kill switch'i resmi `mullvad-daemon` yönetir; bu program yalnızca resmi `mullvad` CLI'sini çalıştırıp durumu gösterir. Electron yok, tarayıcı motoru yok, root yok.

![Mullvad C/GTK3 GUI](assets/screenshot.png)

> Bu proje Mullvad AB ile bağlantılı değildir, resmi olmayan bir ön yüzdür. Hesap, abonelik ve VPN altyapısı Mullvad'e aittir.

## Ne yapar

- Bağlan / kes, durum, çıkış IP'si ve hata nedenini gösterir.
- Ülke ve şehir seçimi: resmi `mullvad relay list` çıktısının tamamı (ölçüm: 48 ülke, 86 şehir).
- Hesap girişi / çıkışı (16 haneli hesap numarası).
- Kill switch, yerel ağ ve açılışta bağlan anahtarları.
- Tek örnek (single instance), 2 saniyelik durum yoklaması.
- Root çalışmaz; komutları `/usr/bin/mullvad` üzerinden `fork/exec` ile çalıştırır, shell kullanmaz.

## Kurulum

### Tek komut (Arch / CachyOS / Manjaro)

```bash
curl -fsSL https://raw.githubusercontent.com/void0x14/mullvad-c-gui/main/install.sh | bash
```

Betik sırayla şunları yapar:

1. `gtk3` ve `base-devel` paketlerini kurar.
2. `mullvad` CLI yoksa `mullvad-vpn-daemon-bin` paketini AUR'dan (paru veya yay) kurar.
3. Arayüzü derler, `/usr/local` altına yerleştirir ve `mullvad-daemon` servisini başlatır.

### Debian / Ubuntu / Fedora / openSUSE

Önce resmi Mullvad paketini kur (daemon + CLI): <https://mullvad.net/tr/download/vpn/linux>

Sonra aynı komutu çalıştır:

```bash
curl -fsSL https://raw.githubusercontent.com/void0x14/mullvad-c-gui/main/install.sh | bash
```

Bu dağıtımlarda betik yalnızca derleme bağımlılıklarını kurar; daemon kurmaz, mevcut resmi kurulumu kullanır.

### Git ile

```bash
git clone https://github.com/void0x14/mullvad-c-gui.git
cd mullvad-c-gui
./install.sh
```

### Seçenekler

| Seçenek | Anlamı |
|---|---|
| `--prefix DIR` | Kurulum kökü (varsayılan `/usr/local`) |
| `--uninstall` | Arayüzü kaldırır; daemon, hesap ve ayarlar kalır |
| `--help` | Yardım |

Kurulum sistem dizinlerine yazar; `sudo` gerekir. Betik root olarak da çalışabilir. `PREFIX` ortam değişkeni de kullanılabilir.

Root yoksa veya `/usr/local` yazılamıyorsa kullanıcı dizinine kur:

```bash
./install.sh --prefix "$HOME/.local"
```

Bu durumda masaüstü girdisi mutlak yolu gösterir; `mullvad-c-gui` komutu için `~/.local/bin` PATH'te olmalıdır.

## Kullanım

Menüden **Mullvad VPN** veya terminalden:

```bash
mullvad-c-gui
mullvad-c-gui --version
mullvad-c-gui --help
```

İlk açılışta hesap numaranı gir, **Log in** de. Ülke ve şehir seçip **Apply**, sonra **Connect** ile bağlan. Bağlantıyı yalnızca bu tıklama başlatır; kurulum betiği VPN'e bağlanmaz.

## Kaldırma

```bash
curl -fsSL https://raw.githubusercontent.com/void0x14/mullvad-c-gui/main/install.sh | bash -s -- --uninstall
```

Depo içinden:

```bash
./install.sh --uninstall
```

Bu işlem yalnızca `mullvad-c-gui` ikilisini, masaüstü girdisini ve simgeyi siler. `mullvad-daemon`, hesap oturumu ve `/etc/mullvad-vpn/settings.json` olduğu gibi kalır.

## DNS, kill switch ve internet kurtarma

Arayüz DNS ayarlarına dokunmaz. DNS'i resmi daemon yönetir; bağlantı kesilince önceki yapılandırmaya döner.

Ölçülen davranış (mullvad-daemon 2026.6, systemd-resolved arka ucu):

- Bağlantı sırasında DNS, tünel arayüzüne link-scope olarak bağlanır; tünel linkinde DNS-over-TLS kapatılır, yukarı akıştaki şifreli DNS (örneğin Quad9 DoT) korunur.
- Bağlantı kesilince DNS tekrar yukarı akış yapılandırmasına döner.
- Varsayılan olarak kill switch kapalıdır. Arayüzden açmadıkça bağlantı kopsa bile internet kesilmez.
- Bağlantı yokken daemon'un nftables kuralları devrede değildir.

Bir şey ters giderse:

```bash
mullvad disconnect
mullvad lockdown-mode set off
sudo systemctl restart mullvad-daemon
resolvectl flush-caches 2>/dev/null || true
```

Durumu doğrula:

```bash
mullvad status
journalctl -u mullvad-daemon -n 50 --no-pager
```

## Kaynaktan derleme

```bash
# Arch
sudo pacman -S --needed gtk3 base-devel

# Debian / Ubuntu
sudo apt install build-essential pkg-config libgtk-3-dev

make
sudo make install
make check
```

`sudo make uninstall` dosyaları siler. `DESTDIR` ve `PREFIX` Makefile değişkenleridir.

## Depo yapısı

| Yol | Görev |
|---|---|
| `mullvad-c-gui.c` | GTK3 arayüzü; tüm mantık tek dosyada |
| `Makefile` | Derleme, kurulum, kaldırma |
| `install.sh` | Tek komut kurucu (insan ve ajan için) |
| `mullvad-c-gui.desktop` | Menü girdisi, `mullvad-vpn.desktop` olarak kurulur |
| `icons/mullvad-c-gui.svg` | Uygulama simgesi |
| `assets/screenshot.png` | Redakte edilmiş ekran görüntüsü |
| `AGENTS.md` | Ajanlar için deterministik kurulum ve doğrulama |

## Gizlilik

Bu depoda hesap numarası, genel IP veya kişisel veri yoktur. Ekran görüntüsündeki hesap numarası, son kullanma tarihi, cihaz adı ve IP kapatılmıştır.

## Lisans

MIT. Ayrıntılar için [LICENSE](LICENSE).
