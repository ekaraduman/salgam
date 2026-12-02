#!/usr/bin/env bash
set -euo pipefail

# --- Renk ve Log Yardımcıları ---
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m' # Renksiz

info()    { echo -e "${BLUE}[BİLGİ]${NC} $1"; }
success() { echo -e "${GREEN}[TAMAM]${NC} $1"; }
warn()    { echo -e "${YELLOW}[UYARI]${NC} $1"; }
error()   { echo -e "${RED}[HATA]${NC} $1" >&2; exit 1; }

echo "Şalgam Kaldırıcı"
echo "----------------------------------------"

# --- 1. Ön Kontroller ---
if [[ $EUID -eq 0 ]]; then
    error "Lütfen bu betiği root/sudo ile ÇALIŞTIRMAYIN. Kullanıcı düzeyindeki XDG yollarının ve MIME eşleştirmelerinin doğru temizlenmesi için gerektiğinde sudo şifresi istenecektir."
fi

DATA_BASE="${XDG_DATA_HOME:-$HOME/.local/share}"
CONFIG_BASE="${XDG_CONFIG_HOME:-$HOME/.config}"
SALGAM_BIN="/usr/local/bin/salgam"
SALGAM_DATA_DIR="$DATA_BASE/salgam"
APPS_DIR="$DATA_BASE/applications"
DESKTOP_FILE="$APPS_DIR/salgam.desktop"
MIMEAPPS_FILE="$CONFIG_BASE/mimeapps.list"

read -r -p "Şalgam'ı kaldırmak istediğinize emin misiniz? [e/H]: " CONFIRM
if [[ ! "$CONFIRM" =~ ^[EeYy]$ ]]; then
    info "Kaldırma işlemi iptal edildi."
    exit 0
fi

# --- 2. İkili Dosyayı Kaldırma ---
if [[ -f "$SALGAM_BIN" ]]; then
    info "$SALGAM_BIN kaldırılıyor (sudo gerekir)..."
    if sudo rm -f "$SALGAM_BIN"; then
        success "$SALGAM_BIN kaldırıldı."
    else
        error "$SALGAM_BIN kaldırılamadı."
    fi
else
    warn "$SALGAM_BIN bulunamadı; atlanıyor."
fi

# --- 3. Yapılandırma ve Veri Dizinini Kaldırma ---
if [[ -d "$SALGAM_DATA_DIR" ]]; then
    info "Yapılandırma dizini ($SALGAM_DATA_DIR) kaldırılıyor..."
    if rm -rf "$SALGAM_DATA_DIR"; then
        success "$SALGAM_DATA_DIR kaldırıldı."
    else
        error "$SALGAM_DATA_DIR kaldırılamadı."
    fi
else
    warn "$SALGAM_DATA_DIR bulunamadı; atlanıyor."
fi

# --- 4. Masaüstü Girişi ve MIME Eşleştirmelerini Kaldırma ---
if [[ -f "$DESKTOP_FILE" ]]; then
    info "Masaüstü girişi ($DESKTOP_FILE) kaldırılıyor..."
    rm -f "$DESKTOP_FILE" || error "$DESKTOP_FILE kaldırılamadı."
    success "Masaüstü girişi kaldırıldı."
else
    warn "$DESKTOP_FILE bulunamadı; atlanıyor."
fi

if [[ -f "$MIMEAPPS_FILE" ]]; then
    info "$MIMEAPPS_FILE içindeki .exe ve .msi MIME eşleştirmeleri temizleniyor..."
    sed -i -E 's/salgam\.desktop;?//g; /^[^=]+=$/d' "$MIMEAPPS_FILE"
    success "MIME eşleştirmeleri temizlendi."
fi

if command -v update-desktop-database &>/dev/null && [[ -d "$APPS_DIR" ]]; then
    update-desktop-database "$APPS_DIR" 2>/dev/null || warn "Masaüstü veritabanı yenilenemedi."
fi

# --- 5. İsteğe Bağlı: Wine ve Winetricks'i Kaldırma ---
echo ""
read -r -p "Wine ve Winetricks'i de kaldırmak istiyor musunuz? (Başka uygulamalar kullanıyorsa atlayın) [e/H]: " REMOVE_WINE
if [[ "$REMOVE_WINE" =~ ^[EeYy]$ ]]; then
    if command -v apt-get &>/dev/null; then
        info "Wine ve Winetricks kaldırılıyor..."
        sudo apt-get remove -y wine winetricks || warn "Wine/Winetricks kaldırılamadı."
        sudo apt-get autoremove -y || true
        success "Wine ve Winetricks kaldırıldı."
    else
        warn "apt-get bulunamadı; lütfen Wine ve Winetricks'i manuel olarak kaldırın."
    fi
else
    info "Wine ve Winetricks kurulu bırakıldı."
fi

echo "----------------------------------------"
success "Şalgam tamamen kaldırıldı."