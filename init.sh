#!/bin/bash

# print "Şalgam'ı kullandığınız için teşekkürler!"

# run `gcc salgam.c evaluator.c $(pkg-config --cflags --libs glib-2.0) -o salgam` and make it accessible in terminal at any place
# run example: salgam args1 args2 args3 or something
# stop initialization if compilation fails and give an error message
# give a success message if successful

# install winetricks and wine if they don't exist (this will be for debian distros, apt install wine & winetricks or something)
# stop initialization if they fail to install and give an error message.
# give a success message if successful

# copy 'parsers.conf' and 'solutions.conf' to $XDG_DATA_HOME/salgam/ if $XDG_DATA_HOME exists as a variable, 
# if not copy them to $HOME/.local/share/salgam/, create the directory salgam if it doesn't exist.
# stop initialization if they fail to install and give an error message.
# give a success message if successful

# make it the default application to open .exe and .msi files. 
# if they fail to install and give an error message.
# give a success message if successful

#!/usr/bin/env bash
set -euo pipefail

# --- Styling & Logging Helpers ---
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m' # No Color

info()    { echo -e "${BLUE}[INFO]${NC} $1"; }
success() { echo -e "${GREEN}[OK]${NC} $1"; }
warn()    { echo -e "${YELLOW}[WARN]${NC} $1"; }
error()   { echo -e "${RED}[ERROR]${NC} $1" >&2; exit 1; }

# Resolve the directory where this script lives so it works from any working directory
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "Şalgam'ı kullandığınız için teşekkürler!"
echo "----------------------------------------"

# --- 1. Pre-flight Checks ---
if [[ $EUID -eq 0 ]]; then
    error "Lütfen bu betiği root/sudo olarak ÇALIŞTIRMAYIN. Gerektiğinde betik sizden sudo yetkisi isteyecek."
fi

if ! command -v apt-get &>/dev/null; then
    error "Bu betik apt-get çalıştırabilen Debian temelli dağıtımlarda çalışmaktadır. Eğer başka bir dağıtımda çalıştırmak istiyorsanız README.md'deki adımları takip edin."
fi

# Verify required local files exist before doing any system changes
for file in "salgam.c" "evaluator.c" "parsers.conf" "solutions.conf"; do
    if [[ ! -f "$SCRIPT_DIR/$file" ]]; then
        error "Gereken '$file' isimli dosya $SCRIPT_DIR'de bulunamadı."
    fi
done

# Cache sudo credentials upfront
info "sudo yetkisi gereken paketleri indirmek için isteniyor..."
sudo -v || error "sudo yetkisi alınamadı."

# --- 2. Build & Desktop Dependencies ---
info "Gereksinimler denetleniyor..."
MISSING_BUILD_DEPS=()
command -v gcc &>/dev/null || MISSING_BUILD_DEPS+=("gcc")
command -v pkg-config &>/dev/null || MISSING_BUILD_DEPS+=("pkg-config")
pkg-config --exists glib-2.0 2>/dev/null || MISSING_BUILD_DEPS+=("libglib2.0-dev")
command -v xdg-mime &>/dev/null || MISSING_BUILD_DEPS+=("xdg-utils")
command -v update-desktop-database &>/dev/null || MISSING_BUILD_DEPS+=("desktop-file-utils")

if [[ ${#MISSING_BUILD_DEPS[@]} -gt 0 ]]; then
    info "Olmayan gereksinimler indiriliyor: ${MISSING_BUILD_DEPS[*]}"
    sudo apt-get update -qq || error "apt-get update çalıştırılamadı."
    sudo apt-get install -y "${MISSING_BUILD_DEPS[@]}" || error "Gereksinimlerin indirilmesi başarısız oldu."
    success "Gereksinimler başarıyla indirildi."
else
    success "Tüm gereksinimler hazır."
fi

# --- 3. Compile & Install Binary Globally ---
info "Şalgam derleniyor..."
BUILD_BIN="$(mktemp /tmp/salgam.XXXXXX)"
trap 'rm -f "$BUILD_BIN"' EXIT

if gcc "$SCRIPT_DIR/salgam.c" "$SCRIPT_DIR/evaluator.c" $(pkg-config --cflags --libs glib-2.0) -o "$BUILD_BIN"; then
    sudo install -m 755 "$BUILD_BIN" /usr/local/bin/salgam || error "Failed to install salgam to /usr/local/bin."
    success "salgam derlendi ve /usr/local/bin/salgam yoluna eklendi (terminalde her yerden erişilebilir)."
else
    error "Derleme başarısız oldu. Kurulum sonlandırılıyor."
fi

# --- 4. Install Wine & Winetricks ---
info "Wine ve Winetricks'in varlığı kontrol ediliyor..."
MISSING_WINE=()
command -v wine &>/dev/null || MISSING_WINE+=("wine")
command -v winetricks &>/dev/null || MISSING_WINE+=("winetricks")

if [[ ${#MISSING_WINE[@]} -gt 0 ]]; then
    info "32-bit (i386) mimari Wine uyumluluğu için etkinleştiriliyor..."
    sudo dpkg --add-architecture i386 || warn "i386 mimarisi etkinleştirilemedi; yine de devam ediliyor."
    
    info "Yükleniyor: ${MISSING_WINE[*]}..."
    sudo apt-get update -qq || error "apt-get update çalıştırılamadı."
    if sudo apt-get install -y "${MISSING_WINE[@]}"; then
        success "Wine ve Winetricks başarıyla indirildi."
    else
        error "Wine veya Winetricks indirmesi başarısız oldu. Kurulum sonlandırılıyor."
    fi
else
    success "Wine ve Winetricks zaten kurulu."
fi

# --- 5. Copy Configuration Files ---
DATA_BASE="${XDG_DATA_HOME:-$HOME/.local/share}"
SALGAM_DATA_DIR="$DATA_BASE/salgam"

info "Konfigürasyon dosyaları $SALGAM_DATA_DIR yoluna ekleniyor..."
if mkdir -p "$SALGAM_DATA_DIR" && cp "$SCRIPT_DIR/parsers.conf" "$SCRIPT_DIR/solutions.conf" "$SALGAM_DATA_DIR/"; then
    success "Konfigürasyon dosyaları $SALGAM_DATA_DIR yoluna eklendi."
else
    error "Konfigürasyon dosyaları $SALGAM_DATA_DIR yoluna eklenemedi. Kurulum sonlandırılıyor."
fi

# --- 6. Register Desktop Entry & Default MIME Associations (.exe and .msi) ---
info "salgam .exe and .msi dosyaları açmak için varsayılan program yapılıyor..."
APPS_DIR="$DATA_BASE/applications"
DESKTOP_FILE="$APPS_DIR/salgam.desktop"

mkdir -p "$APPS_DIR" || error "Failed to create $APPS_DIR."

cat <<EOF > "$DESKTOP_FILE"
[Desktop Entry]
Name=Şalgam
Comment=Run Windows executables and installers with Şalgam
Exec=/usr/local/bin/salgam %f
Terminal=false
Type=Application
Categories=Utility;
MimeType=application/x-ms-dos-executable;application/vnd.microsoft.portable-executable;application/x-msdownload;application/x-msi;
EOF

if update-desktop-database "$APPS_DIR" 2>/dev/null \
    && xdg-mime default salgam.desktop application/x-ms-dos-executable \
    && xdg-mime default salgam.desktop application/vnd.microsoft.portable-executable \
    && xdg-mime default salgam.desktop application/x-msdownload \
    && xdg-mime default salgam.desktop application/x-msi; then
    success "salgam is now the default application for .exe and .msi files."
else
    error "salgam .exe and .msi dosyaları açmak için varsayılan program yapılamadı"
fi

echo "----------------------------------------"
success "Kurulum başarılı! Artık Şalgam'ı terminalden veya .exe/.msi dosyalarına çift tıklayarak kullanabilirsiniz."