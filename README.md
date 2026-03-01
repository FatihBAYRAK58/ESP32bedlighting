# ESP32 Bed Lighting (ESP32 Super Mini)

Bu firmware, ESP32 Super Mini ile yatak altı WS2812 aydınlatma sistemi için hazırlanmıştır.

## Özellikler

- Sağ/Sol PIR tetiklerine göre şeridin iki yarısını bağımsız yönetim
- Tek sayıda LED için merkez LED'in ortak davranışı
- Ana modlar: `Sensör` ve `Animasyon`
- Sensör alt modları: `Fade`, `Instant`, `Wave In`
- Animasyon alt modları: Static Color, Breathing, Flow, Soft Wave, Night Pulse, Scroll, Wave Fade, Wave Color, Lerp, Sparkle Fade, Plasma Drift
- Dark web arayüzü ile canlı ayar + NVS'ye anlık kalıcı kayıt
- Sensör/animasyon için ayrı parlaklık yönetimi
- LED sayısını webden değiştirme (statik maksimum buffer yaklaşımı)
- LDR aktif/pasif ve hassasiyet ayarı
- Watchdog aktif/pasif ve periyodik güvenli restart
- Statik IP fallback (IP/Gateway/Subnet/DNS webden güncellenebilir)
- Cihaz açılışında daima `Sensör Modu` ile başlama

## PlatformIO

`platformio.ini` ESP32-C3 tabanlı kart hedefi için tanımlıdır.

## Wi-Fi

`src/main.cpp` içindeki aşağıdaki alanları kendi ağınıza göre güncelleyin:

- `YOUR_SSID`
- `YOUR_PASS`

## HTTP uçları

- `GET /` : web arayüz
- `GET /api/settings` : mevcut ayarlar (JSON)
- `POST /api/settings` : ayar güncelle (JSON, anında uygula + NVS kaydet)
