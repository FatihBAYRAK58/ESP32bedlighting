#include <Arduino.h>
#include <ArduinoJson.h>
#include <FastLED.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

// ---------------- Pins ----------------
constexpr uint8_t PIN_LDR = 1;
constexpr uint8_t PIN_PIR_RIGHT = 2;
constexpr uint8_t PIN_PIR_LEFT = 3;
constexpr uint8_t PIN_BTN_SUBMODE = 4;
constexpr uint8_t PIN_LED_DATA = 6;
constexpr uint8_t PIN_BTN_MODE = 7;
constexpr uint8_t PIN_WIFI_LED = 8;

// ---------------- LED ----------------
constexpr uint16_t MAX_LED_COUNT = 300;
constexpr uint16_t MIN_LED_COUNT = 1;
constexpr uint32_t FRAME_MS = 20;

CRGB leds[MAX_LED_COUNT];

enum class MainMode : uint8_t { SENSOR = 0, ANIMATION = 1 };
enum class SensorSubMode : uint8_t {
  FADE = 0,
  INSTANT = 1,
  WAVE_IN = 2,
  COUNT
};
enum class AnimSubMode : uint8_t {
  STATIC_COLOR = 0,
  BREATHING,
  FLOW,
  SOFT_WAVE,
  NIGHT_PULSE,
  SCROLL,
  WAVE_FADE,
  WAVE_COLOR,
  LERP,
  SPARKLE_FADE,
  PLASMA_DRIFT,
  COUNT
};

struct Settings {
  uint16_t ledCount = 30;

  uint8_t sensorBrightness = 120;
  uint8_t animationBrightness = 90;
  uint8_t colorR = 255;
  uint8_t colorG = 180;
  uint8_t colorB = 80;

  uint16_t sensorTransitionSeconds = 1;
  uint16_t holdSeconds = 15;

  bool idleEnabled = true;
  bool idleInterruptOnSensor = true;
  uint8_t idleBrightness = 24;

  MainMode mainMode = MainMode::SENSOR;
  SensorSubMode sensorSubMode = SensorSubMode::FADE;
  AnimSubMode animSubMode = AnimSubMode::STATIC_COLOR;

  bool ldrEnabled = false;
  uint16_t ldrThreshold = 2000;

  bool watchdogEnabled = true;
  bool periodicRestartEnabled = false;
  uint16_t periodicRestartMinutes = 24 * 60;

  IPAddress staticIp{192, 168, 1, 88};
  IPAddress gateway{192, 168, 1, 1};
  IPAddress subnet{255, 255, 255, 0};
  IPAddress dns{1, 1, 1, 1};
};

struct SideState {
  bool active = false;
  uint32_t activatedAtMs = 0;
  uint32_t lastTriggerAtMs = 0;
};

Settings settings;
Preferences prefs;
WebServer server(80);
SideState rightSide;
SideState leftSide;

bool watchdogInstalled = false;
uint32_t bootMs = 0;
uint32_t lastFrameMs = 0;
uint32_t lastButtonReadMs = 0;
uint32_t lastWatchdogFeedMs = 0;

// ---------------- Utility ----------------
uint16_t clampLedCount(uint16_t raw) {
  if (raw < MIN_LED_COUNT) return MIN_LED_COUNT;
  if (raw > MAX_LED_COUNT) return MAX_LED_COUNT;
  return raw;
}

uint16_t halfCount() { return settings.ledCount / 2; }

uint32_t transitionMs() {
  return max<uint32_t>(1, static_cast<uint32_t>(settings.sensorTransitionSeconds) * 1000UL);
}

CRGB baseColor() { return CRGB(settings.colorR, settings.colorG, settings.colorB); }

void parseIpOrKeep(const String &text, IPAddress &target) {
  IPAddress parsed;
  if (parsed.fromString(text)) target = parsed;
}

void clearActiveRange() {
  for (uint16_t i = 0; i < settings.ledCount; i++) leds[i] = CRGB::Black;
}

void paintRightHalf(const CRGB &color) {
  for (uint16_t i = 0; i < halfCount(); i++) leds[i] = color;
  if (settings.ledCount % 2 == 1) leds[halfCount()] = color;
}

void paintLeftHalf(const CRGB &color) {
  for (int i = settings.ledCount - 1; i >= static_cast<int>(halfCount()); i--) leds[i] = color;
  if (settings.ledCount % 2 == 1) leds[halfCount()] = color;
}

void paintWaveFromEdge(bool rightSideWave, uint8_t progress255, const CRGB &color) {
  uint16_t half = halfCount();
  uint16_t lit = map(progress255, 0, 255, 0, half + (settings.ledCount % 2));
  if (rightSideWave) {
    for (uint16_t i = 0; i < lit && i < settings.ledCount; i++) leds[i] = color;
  } else {
    for (uint16_t n = 0; n < lit && n < settings.ledCount; n++) {
      int idx = settings.ledCount - 1 - n;
      if (idx >= 0) leds[idx] = color;
    }
  }
}

void refreshWatchdogState() {
  if (settings.watchdogEnabled && !watchdogInstalled) {
    esp_task_wdt_config_t cfg = {
        .timeout_ms = 9000,
        .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
        .trigger_panic = true,
    };
    if (esp_task_wdt_init(&cfg) == ESP_OK) {
      if (esp_task_wdt_add(nullptr) == ESP_OK) watchdogInstalled = true;
    }
  } else if (!settings.watchdogEnabled && watchdogInstalled) {
    esp_task_wdt_delete(nullptr);
    esp_task_wdt_deinit();
    watchdogInstalled = false;
  }
}

// ---------------- Persistence ----------------
void saveSettings() {
  prefs.putUShort("ledCount", settings.ledCount);
  prefs.putUChar("sBr", settings.sensorBrightness);
  prefs.putUChar("aBr", settings.animationBrightness);
  prefs.putUChar("r", settings.colorR);
  prefs.putUChar("g", settings.colorG);
  prefs.putUChar("b", settings.colorB);
  prefs.putUShort("trSec", settings.sensorTransitionSeconds);
  prefs.putUShort("hold", settings.holdSeconds);

  prefs.putBool("idle", settings.idleEnabled);
  prefs.putBool("idleInt", settings.idleInterruptOnSensor);
  prefs.putUChar("idleBr", settings.idleBrightness);

  prefs.putUChar("main", static_cast<uint8_t>(settings.mainMode));
  prefs.putUChar("sMode", static_cast<uint8_t>(settings.sensorSubMode));
  prefs.putUChar("aMode", static_cast<uint8_t>(settings.animSubMode));

  prefs.putBool("ldr", settings.ldrEnabled);
  prefs.putUShort("ldrTh", settings.ldrThreshold);

  prefs.putBool("wdt", settings.watchdogEnabled);
  prefs.putBool("prEn", settings.periodicRestartEnabled);
  prefs.putUShort("prMin", settings.periodicRestartMinutes);

  prefs.putUInt("sip", static_cast<uint32_t>(settings.staticIp));
  prefs.putUInt("gw", static_cast<uint32_t>(settings.gateway));
  prefs.putUInt("sub", static_cast<uint32_t>(settings.subnet));
  prefs.putUInt("dns", static_cast<uint32_t>(settings.dns));
}

void loadSettings() {
  prefs.begin("bedlight", false);

  settings.ledCount = clampLedCount(prefs.getUShort("ledCount", settings.ledCount));
  settings.sensorBrightness = prefs.getUChar("sBr", settings.sensorBrightness);
  settings.animationBrightness = prefs.getUChar("aBr", settings.animationBrightness);
  settings.colorR = prefs.getUChar("r", settings.colorR);
  settings.colorG = prefs.getUChar("g", settings.colorG);
  settings.colorB = prefs.getUChar("b", settings.colorB);

  settings.sensorTransitionSeconds = max<uint16_t>(1, prefs.getUShort("trSec", settings.sensorTransitionSeconds));
  settings.holdSeconds = max<uint16_t>(1, prefs.getUShort("hold", settings.holdSeconds));

  settings.idleEnabled = prefs.getBool("idle", settings.idleEnabled);
  settings.idleInterruptOnSensor = prefs.getBool("idleInt", settings.idleInterruptOnSensor);
  settings.idleBrightness = prefs.getUChar("idleBr", settings.idleBrightness);

  settings.sensorSubMode = static_cast<SensorSubMode>(prefs.getUChar("sMode", static_cast<uint8_t>(settings.sensorSubMode)) % static_cast<uint8_t>(SensorSubMode::COUNT));
  settings.animSubMode = static_cast<AnimSubMode>(prefs.getUChar("aMode", static_cast<uint8_t>(settings.animSubMode)) % static_cast<uint8_t>(AnimSubMode::COUNT));
  settings.mainMode = MainMode::SENSOR;  // always force on boot

  settings.ldrEnabled = prefs.getBool("ldr", settings.ldrEnabled);
  settings.ldrThreshold = prefs.getUShort("ldrTh", settings.ldrThreshold);

  settings.watchdogEnabled = prefs.getBool("wdt", settings.watchdogEnabled);
  settings.periodicRestartEnabled = prefs.getBool("prEn", settings.periodicRestartEnabled);
  settings.periodicRestartMinutes = max<uint16_t>(1, prefs.getUShort("prMin", settings.periodicRestartMinutes));

  settings.staticIp = IPAddress(prefs.getUInt("sip", static_cast<uint32_t>(settings.staticIp)));
  settings.gateway = IPAddress(prefs.getUInt("gw", static_cast<uint32_t>(settings.gateway)));
  settings.subnet = IPAddress(prefs.getUInt("sub", static_cast<uint32_t>(settings.subnet)));
  settings.dns = IPAddress(prefs.getUInt("dns", static_cast<uint32_t>(settings.dns)));
}

// ---------------- Runtime input ----------------
void triggerSide(SideState &side) {
  side.active = true;
  side.activatedAtMs = millis();
  side.lastTriggerAtMs = millis();
}

void runButtonAndSensorInput() {
  if (millis() - lastButtonReadMs < 20) return;
  lastButtonReadMs = millis();

  static bool oldMode = true;
  static bool oldSub = true;

  bool modePin = digitalRead(PIN_BTN_MODE);
  bool subPin = digitalRead(PIN_BTN_SUBMODE);

  if (oldMode && !modePin) {
    settings.mainMode = (settings.mainMode == MainMode::SENSOR) ? MainMode::ANIMATION : MainMode::SENSOR;
    saveSettings();
  }

  if (oldSub && !subPin) {
    if (settings.mainMode == MainMode::SENSOR) {
      settings.sensorSubMode = static_cast<SensorSubMode>((static_cast<uint8_t>(settings.sensorSubMode) + 1) % static_cast<uint8_t>(SensorSubMode::COUNT));
    } else {
      settings.animSubMode = static_cast<AnimSubMode>((static_cast<uint8_t>(settings.animSubMode) + 1) % static_cast<uint8_t>(AnimSubMode::COUNT));
    }
    saveSettings();
  }

  oldMode = modePin;
  oldSub = subPin;

  if (digitalRead(PIN_PIR_RIGHT) == LOW) triggerSide(rightSide);
  if (digitalRead(PIN_PIR_LEFT) == LOW) triggerSide(leftSide);
}

// ---------------- Rendering ----------------
void renderIdleAnimation() {
  clearActiveRange();
  const uint32_t t = millis() / 14;
  for (uint16_t i = 0; i < settings.ledCount; i += 5) {
    uint8_t v = beatsin8(11, 8, settings.idleBrightness, 0, i * 7 + t);
    leds[i] = CHSV((t + i * 8) & 0xFF, 210, v);
  }
}

void renderSensorSide(bool right, const SideState &side) {
  if (!side.active) return;

  CRGB c = baseColor();
  uint32_t elapsed = millis() - side.activatedAtMs;
  uint8_t progress = map(min(elapsed, transitionMs()), 0UL, transitionMs(), 0UL, 255UL);

  switch (settings.sensorSubMode) {
    case SensorSubMode::INSTANT:
      if (right) paintRightHalf(c);
      else paintLeftHalf(c);
      break;
    case SensorSubMode::WAVE_IN:
      paintWaveFromEdge(right, progress, c);
      break;
    case SensorSubMode::FADE:
    default:
      c.nscale8_video(progress);
      if (right) paintRightHalf(c);
      else paintLeftHalf(c);
      break;
  }
}

void updateSensorTimeouts() {
  const uint32_t holdMs = static_cast<uint32_t>(settings.holdSeconds) * 1000UL;
  uint32_t now = millis();
  if (rightSide.active && (now - rightSide.lastTriggerAtMs) >= holdMs) rightSide.active = false;
  if (leftSide.active && (now - leftSide.lastTriggerAtMs) >= holdMs) leftSide.active = false;
}

bool sensorAllowedByLdr() {
  if (!settings.ldrEnabled) return true;
  int raw = analogRead(PIN_LDR);
  return raw < settings.ldrThreshold;
}

void renderSensorMode() {
  updateSensorTimeouts();
  bool activity = rightSide.active || leftSide.active;

  if (!sensorAllowedByLdr()) {
    clearActiveRange();
    return;
  }

  bool runIdle = settings.idleEnabled;
  if (settings.idleInterruptOnSensor && activity) runIdle = false;

  if (runIdle) renderIdleAnimation();
  else clearActiveRange();

  renderSensorSide(true, rightSide);
  renderSensorSide(false, leftSide);
}

void renderAnimationMode() {
  clearActiveRange();
  const uint32_t t = millis();

  switch (settings.animSubMode) {
    case AnimSubMode::STATIC_COLOR:
      fill_solid(leds, settings.ledCount, baseColor());
      break;

    case AnimSubMode::BREATHING: {
      uint8_t v = beatsin8(10, 12, 255);
      CRGB c = baseColor();
      c.nscale8_video(v);
      fill_solid(leds, settings.ledCount, c);
      break;
    }

    case AnimSubMode::FLOW:
      for (uint16_t i = 0; i < settings.ledCount; i++) leds[i] = CHSV((i * 9 + t / 12) & 0xFF, 220, 190);
      break;

    case AnimSubMode::SOFT_WAVE:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        uint8_t v = sin8((i * 9) + (t / 8));
        leds[i] = CHSV((settings.colorR + i * 4) & 0xFF, 180, scale8(v, 200));
      }
      break;

    case AnimSubMode::NIGHT_PULSE:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        uint8_t v = beatsin8(4, 4, 100, 0, i * 11);
        leds[i] = CRGB(0, 0, v);
      }
      break;

    case AnimSubMode::SCROLL:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        leds[i] = ((i + (t / 40)) % 7 == 0) ? baseColor() : CRGB::Black;
      }
      break;

    case AnimSubMode::WAVE_FADE:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        uint8_t v = beatsin8(9, 0, 255, 0, i * 14);
        CRGB c = baseColor();
        c.nscale8_video(v);
        leds[i] = c;
      }
      break;

    case AnimSubMode::WAVE_COLOR:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        leds[i] = CHSV((sin8(i * 10 + t / 10) + t / 25), 240, 200);
      }
      break;

    case AnimSubMode::LERP: {
      CRGB target = CRGB(settings.colorB, settings.colorR, settings.colorG);
      uint8_t amount = beatsin8(5, 0, 255);
      CRGB mixed = blend(baseColor(), target, amount);
      fill_solid(leds, settings.ledCount, mixed);
      break;
    }

    case AnimSubMode::SPARKLE_FADE: {
      fadeToBlackBy(leds, settings.ledCount, 24);
      uint16_t idx = random16(settings.ledCount);
      leds[idx] += baseColor();
      break;
    }

    case AnimSubMode::PLASMA_DRIFT:
      for (uint16_t i = 0; i < settings.ledCount; i++) {
        uint8_t p = cubicwave8(i * 12 + (t / 7)) + cos8(i * 8 + (t / 9));
        leds[i] = CHSV(p + (t / 20), 240, 210);
      }
      break;

    default:
      fill_solid(leds, settings.ledCount, CRGB::Black);
      break;
  }
}

void renderFrame() {
  FastLED.setBrightness(settings.mainMode == MainMode::SENSOR ? settings.sensorBrightness : settings.animationBrightness);
  if (settings.mainMode == MainMode::SENSOR) renderSensorMode();
  else renderAnimationMode();
  FastLED.show();
}

// ---------------- HTTP ----------------
void appendSettingsJson(JsonDocument &doc) {
  doc["ledCount"] = settings.ledCount;
  doc["sensorBrightness"] = settings.sensorBrightness;
  doc["animationBrightness"] = settings.animationBrightness;
  doc["colorR"] = settings.colorR;
  doc["colorG"] = settings.colorG;
  doc["colorB"] = settings.colorB;
  doc["sensorTransitionSeconds"] = settings.sensorTransitionSeconds;
  doc["holdSeconds"] = settings.holdSeconds;

  doc["idleEnabled"] = settings.idleEnabled;
  doc["idleInterruptOnSensor"] = settings.idleInterruptOnSensor;
  doc["idleBrightness"] = settings.idleBrightness;

  doc["mainMode"] = static_cast<uint8_t>(settings.mainMode);
  doc["sensorSubMode"] = static_cast<uint8_t>(settings.sensorSubMode);
  doc["animSubMode"] = static_cast<uint8_t>(settings.animSubMode);

  doc["ldrEnabled"] = settings.ldrEnabled;
  doc["ldrThreshold"] = settings.ldrThreshold;

  doc["watchdogEnabled"] = settings.watchdogEnabled;
  doc["periodicRestartEnabled"] = settings.periodicRestartEnabled;
  doc["periodicRestartMinutes"] = settings.periodicRestartMinutes;

  doc["localIp"] = WiFi.localIP().toString();
  doc["staticIp"] = settings.staticIp.toString();
  doc["gateway"] = settings.gateway.toString();
  doc["subnet"] = settings.subnet.toString();
  doc["dns"] = settings.dns.toString();
}

void applySettingsJson(JsonDocument &doc) {
  if (doc["ledCount"].is<uint16_t>()) settings.ledCount = clampLedCount(doc["ledCount"].as<uint16_t>());

  if (doc["sensorBrightness"].is<uint8_t>()) settings.sensorBrightness = doc["sensorBrightness"].as<uint8_t>();
  if (doc["animationBrightness"].is<uint8_t>()) settings.animationBrightness = doc["animationBrightness"].as<uint8_t>();

  if (doc["colorR"].is<uint8_t>()) settings.colorR = doc["colorR"].as<uint8_t>();
  if (doc["colorG"].is<uint8_t>()) settings.colorG = doc["colorG"].as<uint8_t>();
  if (doc["colorB"].is<uint8_t>()) settings.colorB = doc["colorB"].as<uint8_t>();

  if (doc["sensorTransitionSeconds"].is<uint16_t>()) settings.sensorTransitionSeconds = max<uint16_t>(1, doc["sensorTransitionSeconds"].as<uint16_t>());
  if (doc["holdSeconds"].is<uint16_t>()) settings.holdSeconds = max<uint16_t>(1, doc["holdSeconds"].as<uint16_t>());

  if (doc["idleEnabled"].is<bool>()) settings.idleEnabled = doc["idleEnabled"].as<bool>();
  if (doc["idleInterruptOnSensor"].is<bool>()) settings.idleInterruptOnSensor = doc["idleInterruptOnSensor"].as<bool>();
  if (doc["idleBrightness"].is<uint8_t>()) settings.idleBrightness = doc["idleBrightness"].as<uint8_t>();

  if (doc["mainMode"].is<uint8_t>()) settings.mainMode = static_cast<MainMode>(doc["mainMode"].as<uint8_t>() % 2);
  if (doc["sensorSubMode"].is<uint8_t>()) settings.sensorSubMode = static_cast<SensorSubMode>(doc["sensorSubMode"].as<uint8_t>() % static_cast<uint8_t>(SensorSubMode::COUNT));
  if (doc["animSubMode"].is<uint8_t>()) settings.animSubMode = static_cast<AnimSubMode>(doc["animSubMode"].as<uint8_t>() % static_cast<uint8_t>(AnimSubMode::COUNT));

  if (doc["ldrEnabled"].is<bool>()) settings.ldrEnabled = doc["ldrEnabled"].as<bool>();
  if (doc["ldrThreshold"].is<uint16_t>()) settings.ldrThreshold = doc["ldrThreshold"].as<uint16_t>();

  if (doc["watchdogEnabled"].is<bool>()) settings.watchdogEnabled = doc["watchdogEnabled"].as<bool>();
  if (doc["periodicRestartEnabled"].is<bool>()) settings.periodicRestartEnabled = doc["periodicRestartEnabled"].as<bool>();
  if (doc["periodicRestartMinutes"].is<uint16_t>()) settings.periodicRestartMinutes = max<uint16_t>(1, doc["periodicRestartMinutes"].as<uint16_t>());

  if (doc["staticIp"].is<const char *>()) parseIpOrKeep(doc["staticIp"].as<String>(), settings.staticIp);
  if (doc["gateway"].is<const char *>()) parseIpOrKeep(doc["gateway"].as<String>(), settings.gateway);
  if (doc["subnet"].is<const char *>()) parseIpOrKeep(doc["subnet"].as<String>(), settings.subnet);
  if (doc["dns"].is<const char *>()) parseIpOrKeep(doc["dns"].as<String>(), settings.dns);

  refreshWatchdogState();
  saveSettings();
}

const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset='utf-8'/><meta name='viewport' content='width=device-width,initial-scale=1'/>
<title>ESP32 Bed Lighting</title>
<style>
:root{--bg:#0d1117;--panel:#161b22;--text:#e6edf3;--muted:#8b949e;--acc:#58a6ff}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font-family:Inter,system-ui,sans-serif}
.wrap{max-width:1000px;margin:20px auto;padding:16px}.card{background:var(--panel);border-radius:14px;padding:14px;margin-bottom:12px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px}label{display:block;font-size:13px;color:var(--muted)}
input,select{width:100%;margin-top:6px;background:#0b0f14;color:var(--text);border:1px solid #30363d;border-radius:8px;padding:10px}
h2{margin:0 0 10px 0}.mode{display:flex;flex-wrap:wrap;gap:8px}.pill{padding:8px 10px;background:#0b0f14;border:1px solid #30363d;border-radius:999px}
</style></head><body><div class='wrap'>
<div class='card'><h2>ESP32 Bed Lighting</h2><div class='mode'><div class='pill' id='localIp'>IP: -</div><div class='pill' id='staticIpPill'>Static: -</div></div></div>
<div class='card'><h2>Sensör Modu</h2><div class='grid'>
<div><label>Ana Mod</label><select id='mainMode'><option value='0'>Sensör</option><option value='1'>Animasyon</option></select></div>
<div><label>Sensör Alt Mod</label><select id='sensorSubMode'><option value='0'>Fade</option><option value='1'>Instant</option><option value='2'>Wave In</option></select></div>
<div><label>LED Sayısı</label><input id='ledCount' type='number' min='1' max='300'/></div>
<div><label>Sensör Parlaklığı</label><input id='sensorBrightness' type='range' min='1' max='255'/></div>
<div><label>Oluşma Süresi (sn)</label><input id='sensorTransitionSeconds' type='number' min='1' max='30'/></div>
<div><label>Yanık Kalma (sn)</label><input id='holdSeconds' type='number' min='1' max='1800'/></div>
<div><label>Idle Aktif</label><select id='idleEnabled'><option value='true'>Açık</option><option value='false'>Kapalı</option></select></div>
<div><label>Idle sensörle kesilsin</label><select id='idleInterruptOnSensor'><option value='true'>Evet</option><option value='false'>Hayır</option></select></div>
<div><label>Idle Parlaklığı</label><input id='idleBrightness' type='range' min='1' max='80'/></div>
</div></div>
<div class='card'><h2>Animasyon Modu</h2><div class='grid'>
<div><label>Animasyon Alt Mod</label><select id='animSubMode'><option value='0'>Static Color</option><option value='1'>Breathing</option><option value='2'>Flow</option><option value='3'>Soft Wave</option><option value='4'>Night Pulse</option><option value='5'>Scroll</option><option value='6'>Wave Fade</option><option value='7'>Wave Color</option><option value='8'>Lerp</option><option value='9'>Sparkle Fade</option><option value='10'>Plasma Drift</option></select></div>
<div><label>Animasyon Parlaklığı</label><input id='animationBrightness' type='range' min='1' max='255'/></div>
<div><label>R</label><input id='colorR' type='number' min='0' max='255'/></div>
<div><label>G</label><input id='colorG' type='number' min='0' max='255'/></div>
<div><label>B</label><input id='colorB' type='number' min='0' max='255'/></div>
</div></div>
<div class='card'><h2>Sistem</h2><div class='grid'>
<div><label>LDR Aktif</label><select id='ldrEnabled'><option value='true'>Açık</option><option value='false'>Kapalı</option></select></div>
<div><label>LDR Eşiği</label><input id='ldrThreshold' type='number' min='0' max='4095'/></div>
<div><label>Watchdog</label><select id='watchdogEnabled'><option value='true'>Açık</option><option value='false'>Kapalı</option></select></div>
<div><label>Periyodik Reset</label><select id='periodicRestartEnabled'><option value='true'>Açık</option><option value='false'>Kapalı</option></select></div>
<div><label>Reset Periyodu (dk)</label><input id='periodicRestartMinutes' type='number' min='1' max='10080'/></div>
</div></div>
<div class='card'><h2>IP Ayarları</h2><div class='grid'>
<div><label>Statik IP (fallback)</label><input id='staticIp' type='text' placeholder='192.168.1.88'/></div>
<div><label>Gateway</label><input id='gateway' type='text' placeholder='192.168.1.1'/></div>
<div><label>Subnet</label><input id='subnet' type='text' placeholder='255.255.255.0'/></div>
<div><label>DNS</label><input id='dns' type='text' placeholder='1.1.1.1'/></div>
</div></div>
</div>
<script>
const ids=['ledCount','sensorBrightness','animationBrightness','colorR','colorG','colorB','sensorTransitionSeconds','holdSeconds','idleEnabled','idleInterruptOnSensor','idleBrightness','mainMode','sensorSubMode','animSubMode','ldrEnabled','ldrThreshold','watchdogEnabled','periodicRestartEnabled','periodicRestartMinutes','staticIp','gateway','subnet','dns'];
let busy=false;
function toVal(v){if(v===true||v===false)return String(v);return String(v??'');}
async function pull(){const st=await (await fetch('/api/settings')).json();for(const k of ids){const el=document.getElementById(k);if(el)el.value=toVal(st[k]);}
document.getElementById('localIp').innerText='IP: '+st.localIp;document.getElementById('staticIpPill').innerText='Static: '+st.staticIp;}
async function push(){if(busy)return;busy=true;const p={};for(const k of ids){const el=document.getElementById(k);if(!el)continue;let v=el.value;
if(v==='true'||v==='false')v=(v==='true'); else if(el.type!=='text' && !Number.isNaN(Number(v))) v=Number(v); p[k]=v;}
await fetch('/api/settings',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(p)});busy=false;}
window.addEventListener('DOMContentLoaded',()=>{for(const k of ids){const el=document.getElementById(k);if(el)el.addEventListener('change',push);}pull();});
</script></body></html>)HTML";

void setupHttp() {
  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });

  server.on("/api/settings", HTTP_GET, []() {
    JsonDocument doc;
    appendSettingsJson(doc);
    String body;
    serializeJson(doc, body);
    server.send(200, "application/json", body);
  });

  server.on("/api/settings", HTTP_POST, []() {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, server.arg("plain"));
    if (err) {
      server.send(400, "application/json", "{\"ok\":false,\"reason\":\"json\"}");
      return;
    }
    applySettingsJson(doc);
    server.send(200, "application/json", "{\"ok\":true}");
  });

  server.begin();
}

// ---------------- Networking ----------------
void connectWifi() {
  pinMode(PIN_WIFI_LED, OUTPUT);

  WiFi.mode(WIFI_STA);
  WiFi.config(settings.staticIp, settings.gateway, settings.subnet, settings.dns);

  const char *ssid = "YOUR_SSID";
  const char *password = "YOUR_PASS";

  WiFi.begin(ssid, password);

  uint32_t startMs = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startMs < 15000) {
    digitalWrite(PIN_WIFI_LED, (millis() / 160) % 2);
    delay(50);
  }

  digitalWrite(PIN_WIFI_LED, WiFi.status() == WL_CONNECTED ? HIGH : LOW);
}

void maybeSafeRestart() {
  if (!settings.periodicRestartEnabled) return;

  uint32_t periodMs = static_cast<uint32_t>(settings.periodicRestartMinutes) * 60000UL;
  if (periodMs == 0) return;

  if (millis() - bootMs >= periodMs) {
    clearActiveRange();
    FastLED.show();
    delay(100);
    ESP.restart();
  }
}

void setup() {
  pinMode(PIN_PIR_RIGHT, INPUT_PULLUP);
  pinMode(PIN_PIR_LEFT, INPUT_PULLUP);
  pinMode(PIN_BTN_SUBMODE, INPUT_PULLUP);
  pinMode(PIN_BTN_MODE, INPUT_PULLUP);
  pinMode(PIN_LDR, INPUT_PULLUP);

  Serial.begin(115200);
  loadSettings();

  FastLED.addLeds<WS2812, PIN_LED_DATA, GRB>(leds, MAX_LED_COUNT);
  FastLED.clear(true);

  connectWifi();
  setupHttp();
  refreshWatchdogState();

  bootMs = millis();
}

void loop() {
  server.handleClient();
  runButtonAndSensorInput();

  if (millis() - lastFrameMs >= FRAME_MS) {
    lastFrameMs = millis();
    renderFrame();
    maybeSafeRestart();
  }

  if (watchdogInstalled && millis() - lastWatchdogFeedMs >= 1000) {
    lastWatchdogFeedMs = millis();
    esp_task_wdt_reset();
  }
}
