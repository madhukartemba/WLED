#include "wled.h"
#include <APDS9930.h>
#include <RD_03E.h>

/*
 * Presense usermod
 *
 * Turns the strip on/off automatically using an Ai-Thinker RD-03E mmWave radar
 * (UART, Serial1) and an APDS-9930 ambient light sensor (I2C).
 *
 * Modes:
 *   RADAR_AND_LIGHT - on while someone is present AND the room is dark
 *   RADAR_ONLY      - on while someone is present
 *   LIGHT_ONLY      - on while the room is dark
 *
 * Night mode (reduced motion): during the night window (or always, if set) the
 * radar only counts *large* movements - the person moving at least
 * `minMovement` cm away from where they were resting for `minDuration` ms -
 * so turning over in bed doesn't switch the lights on, but getting up does.
 * Night mode can use its own timeout and a dimmer brightness.
 * The schedule needs a valid clock (enable NTP in Time & Macros settings).
 *
 * Radar sensitivity (hardware): the RD-03E's detection thresholds are set
 * over UART - 100% = factory thresholds, 50% = half as sensitive. Day and night
 * use separate values; 0 leaves the module's own settings untouched.
 *
 * The usermod only switches the strip when its *desired* state changes, so a
 * manual on/off (web UI, Home Assistant, buttons) is respected until the next
 * presence/darkness change.
 *
 * Wiring defaults: radar RX 18 / TX 19, APDS-9930 on WLED's global I2C pins
 * (falls back to SDA 21 / SCL 22 when those are not configured).
 */

class PresenseUsermod : public Usermod
{
private:
  enum PresenseMode : uint8_t
  {
    PM_RADAR_AND_LIGHT = 0,
    PM_RADAR_ONLY = 1,
    PM_LIGHT_ONLY = 2,
  };
  static constexpr uint8_t NUM_MODES = 3;

  enum NightMode : uint8_t
  {
    NIGHT_OFF = 0,      // never use reduced motion
    NIGHT_SCHEDULE = 1, // between nightStart and nightEnd
    NIGHT_ALWAYS = 2,   // always use reduced motion
  };
  static constexpr uint8_t NUM_NIGHT_MODES = 3;

  enum LightSensorState : uint8_t
  {
    LIGHT_UNKNOWN = 0, // not read yet
    LIGHT_OK,
    LIGHT_FAILED // init failed or too many consecutive read errors
  };

  static constexpr unsigned long AMBIENT_LIGHT_CHECK_DELAY = 1000; // ms between light readings
  static constexpr uint8_t LIGHT_FAIL_LIMIT = 5;                   // consecutive read errors before the sensor counts as failed
  static constexpr unsigned long RADAR_STALE_MS = 5000;            // radar data older than this is ignored
  static constexpr unsigned long STARTUP_GRACE_MS = 5000;          // max wait for first radar frame before acting
  static constexpr unsigned long ERROR_LOG_INTERVAL = 60000;
  static constexpr int8_t FALLBACK_SDA = 21;
  static constexpr int8_t FALLBACK_SCL = 22;

  APDS9930 apds;
  RD_03E radar = RD_03E(Serial1);

  // --- settings (persisted in cfg.json under "Presense")
  bool enabled = true;
  uint8_t mode = PM_RADAR_AND_LIGHT;
  unsigned long radarTimeout = 60000; // ms to stay "present" after the radar stops detecting
  float ambientLightThreshold = 15;   // lux; below this counts as dark
  float ambientLightHysteresis = 5;   // lux; must rise above threshold + this to count as bright again
  int8_t radarPins[2] = {18, 19};     // RX, TX
  uint16_t radarSensitivity = 100;    // %, 0 = don't configure the module

  // night mode settings
  uint8_t nightMode = NIGHT_SCHEDULE;
  uint16_t nightStart = 22 * 60 + 30; // minutes after midnight (local time)
  uint16_t nightEnd = 7 * 60;
  uint16_t nightMinMovement = 50;      // cm away from the resting position
  unsigned long nightMinDuration = 1000; // ms the movement must last
  unsigned long nightTimeout = 120000; // ms to stay on after the last large movement
  uint8_t nightBrightness = 0;         // brightness when switching on at night, 0 = normal brightness
  uint16_t nightRadarSensitivity = 50; // %, 0 = don't configure the module

  // --- runtime state
  bool initDone = false;
  bool sensorsInitialized = false;
  bool radarPinsAllocated = false;
  bool i2cPinsAllocated = false;
  unsigned long setupTime = 0;
  bool ready = false;

  LightSensorState lightState = LIGHT_UNKNOWN;
  uint8_t lightReadFailures = 0;
  bool dark = false;
  float ambientLight = 0;
  unsigned long lastAmbientLightCheck = 0;
  unsigned long lastLightErrorLog = 0;

  bool humanPresent = false;
  unsigned long lastPresenceTime = 0;
  bool nightActive = false;
  unsigned long lastSeenSignificantMotion = 0;

  uint16_t appliedSensitivity = 0; // last sensitivity the module ACKed, 0 = unknown
  uint16_t pendingSensitivity = 0;
  uint8_t sensitivityFailures = 0;
  unsigned long lastSensitivityAttempt = 0;
  static constexpr uint8_t SENSITIVITY_MAX_TRIES = 3;
  static constexpr unsigned long SENSITIVITY_RETRY_MS = 10000;

  bool haveDesiredState = false;
  bool lastDesiredState = false;
  bool nightBrightnessApplied = false; // we switched on at night brightness
  uint8_t briLastBeforeNight = 0;      // briLast to restore after a night-time switch-on

  // strings used more than once
  static const char _name[];
  static const char _enabled[];
  static const char _radarTimeout[];
  static const char _mode[];
  static const char _ambientLightThreshold[];
  static const char _ambientLightHysteresis[];
  static const char _ambientLight[];
  static const char _radarStatus[];
  static const char _radarDistance[];
  static const char _radarLastSucessfulRead[];
  static const char _pin[];
  static const char _night[];
  static const char _start[];
  static const char _end[];
  static const char _minMovement[];
  static const char _minDuration[];
  static const char _timeout[];
  static const char _brightness[];
  static const char _radarSensitivity[];
  static const char *const _modes[];
  static const char *const _nightModes[];
  static const char *const _radarStatuses[];

  // ---------------------------------------------------------------- helpers

  static uint8_t parseEnum(JsonVariant v, const char *const names[], uint8_t count, uint8_t fallback)
  {
    if (v.is<const char *>())
    {
      const char *s = v.as<const char *>();
      for (uint8_t i = 0; i < count; i++)
        if (strcmp_P(s, names[i]) == 0)
          return i;
      return fallback;
    }
    if (v.is<int>())
    {
      int i = v.as<int>();
      if (i >= 0 && i < count)
        return i;
    }
    return fallback;
  }

  // "HH:MM" -> minutes after midnight; returns false if invalid
  static bool parseTime(JsonVariant v, uint16_t &minutes)
  {
    if (!v.is<const char *>())
      return false;
    unsigned h, m;
    if (sscanf(v.as<const char *>(), "%u:%u", &h, &m) != 2 || h > 23 || m > 59)
      return false;
    minutes = h * 60 + m;
    return true;
  }

  static String formatTime(uint16_t minutes)
  {
    char buf[6];
    snprintf_P(buf, sizeof(buf), PSTR("%02u:%02u"), minutes / 60, minutes % 60);
    return String(buf);
  }

  static const char *radarStatusName(int status)
  {
    if (status < 0 || status > 2)
      status = 0;
    return _radarStatuses[status];
  }

  static bool timeIsValid() { return toki.getTimeSource() > TOKI_TS_NONE; }

  bool radarDataFresh()
  {
    unsigned long last = radar.getLastSucessfulRead();
    return last != 0 && millis() - last < RADAR_STALE_MS;
  }

  bool isNightTime()
  {
    switch (nightMode)
    {
    case NIGHT_ALWAYS:
      return true;
    case NIGHT_SCHEDULE:
    {
      if (!timeIsValid() || nightStart == nightEnd)
        return false;
      uint16_t now = hour(localTime) * 60 + minute(localTime);
      if (nightStart < nightEnd)
        return now >= nightStart && now < nightEnd;
      return now >= nightStart || now < nightEnd; // window crosses midnight
    }
    default:
      return false;
    }
  }

  void applyMotionFilterSettings()
  {
    radar.setMotionFilter(nightMinMovement / 100.0f, nightMinDuration);
  }

  // ---------------------------------------------------------------- sensors

  void initSensors()
  {
    if (sensorsInitialized)
      return;
    sensorsInitialized = true;

    beginI2C();
    if (apds.init() && apds.enableLightSensor(false))
    {
      readAmbientLight(); // seed the darkness state before the first decision
    }
    else
    {
      lightState = LIGHT_FAILED;
      DEBUG_PRINTLN(F("Presense: APDS-9930 init failed"));
    }
    applyMotionFilterSettings();
    beginRadar();
    setupTime = millis();
    ready = false;
  }

  void beginI2C()
  {
    if (i2c_sda >= 0 && i2c_scl >= 0)
      return; // WLED already started Wire on the global I2C pins

    PinManagerPinType pins[2] = {{FALLBACK_SDA, true}, {FALLBACK_SCL, true}};
    if (PinManager::allocateMultiplePins(pins, 2, PinOwner::HW_I2C))
    {
      i2cPinsAllocated = true;
      Wire.begin(FALLBACK_SDA, FALLBACK_SCL);
    }
    else
    {
      DEBUG_PRINTLN(F("Presense: could not allocate fallback I2C pins 21/22"));
    }
  }

  bool beginRadar()
  {
    if (radarPins[0] < 0 || radarPins[1] < 0)
      return false;
    PinManagerPinType pins[2] = {{radarPins[0], false}, {radarPins[1], true}};
    if (!PinManager::allocateMultiplePins(pins, 2, PinOwner::UM_Unspecified))
    {
      DEBUG_PRINTLN(F("Presense: radar pins unavailable"));
      return false;
    }
    radarPinsAllocated = true;
    radar.begin(radarPins[0], radarPins[1]);
    appliedSensitivity = 0; // (re)apply sensitivity once the radar talks
    pendingSensitivity = 0;
    return true;
  }

  void endRadar()
  {
    if (!radarPinsAllocated)
      return;
    Serial1.end();
    PinManager::deallocatePin(radarPins[0], PinOwner::UM_Unspecified);
    PinManager::deallocatePin(radarPins[1], PinOwner::UM_Unspecified);
    radarPinsAllocated = false;
  }

  void readAmbientLight()
  {
    if (lightState == LIGHT_FAILED && lightReadFailures == 0)
      return; // init failed, don't hammer the bus

    float lux;
    if (!apds.readAmbientLightLux(lux))
    {
      if (lightReadFailures < 255)
        lightReadFailures++;
      if (lightReadFailures >= LIGHT_FAIL_LIMIT)
        lightState = LIGHT_FAILED;
      if (millis() - lastLightErrorLog > ERROR_LOG_INTERVAL)
      {
        lastLightErrorLog = millis();
        DEBUG_PRINTLN(F("Presense: error reading APDS-9930"));
      }
      return; // keep the last known darkness state on transient errors
    }

    lightReadFailures = 0;
    lightState = LIGHT_OK;
    ambientLight = lux;
    if (dark)
    {
      if (lux > ambientLightThreshold + ambientLightHysteresis)
        dark = false;
    }
    else if (lux < ambientLightThreshold)
    {
      dark = true;
    }
  }

  void updateAmbientLight()
  {
    if (millis() - lastAmbientLightCheck < AMBIENT_LIGHT_CHECK_DELAY)
      return;
    lastAmbientLightCheck = millis();
    readAmbientLight();
  }

  void updatePresence()
  {
    if (!radarPinsAllocated)
    {
      humanPresent = false;
      return;
    }
    radar.run();

    unsigned long now = millis();
    bool detected = false;
    if (radarDataFresh())
    {
      if (nightActive)
      {
        // reduced motion: only large movements count
        unsigned long sig = radar.getLastSignificantMotion();
        detected = sig != lastSeenSignificantMotion;
        lastSeenSignificantMotion = sig;
      }
      else
      {
        detected = radar.isHumanPresent();
      }
    }

    if (detected)
    {
      lastPresenceTime = now;
      humanPresent = true;
    }
    else if (humanPresent && now - lastPresenceTime > (nightActive ? nightTimeout : radarTimeout))
    {
      humanPresent = false;
    }
  }

  void updateNightMode()
  {
    bool night = isNightTime();
    if (night == nightActive)
      return;
    nightActive = night;
    // don't let a movement from before the switch count as a new one
    lastSeenSignificantMotion = radar.getLastSignificantMotion();
    DEBUG_PRINTF_P(PSTR("Presense: night mode %s\n"), night ? "on" : "off");
  }

  static uint16_t clampSensitivity(uint16_t v) { return v == 0 ? 0 : constrain(v, 10, 400); }

  uint16_t wantedSensitivity() { return nightActive ? nightRadarSensitivity : radarSensitivity; }

  // Push the day/night sensitivity to the radar. Blocks briefly (config mode
  // round trip); gives up after a few failures until the setting changes.
  void updateRadarSensitivity()
  {
    if (!radarPinsAllocated)
      return;
    uint16_t wanted = wantedSensitivity();
    if (wanted == 0 || wanted == appliedSensitivity)
      return;
    if (wanted != pendingSensitivity)
    {
      pendingSensitivity = wanted;
      sensitivityFailures = 0;
      lastSensitivityAttempt = 0;
    }
    if (sensitivityFailures >= SENSITIVITY_MAX_TRIES)
      return;
    if (lastSensitivityAttempt != 0 && millis() - lastSensitivityAttempt < SENSITIVITY_RETRY_MS)
      return;

    lastSensitivityAttempt = millis();
    if (lastSensitivityAttempt == 0)
      lastSensitivityAttempt = 1;
    if (radar.setSensitivity(wanted))
    {
      appliedSensitivity = wanted;
      sensitivityFailures = 0;
      DEBUG_PRINTF_P(PSTR("Presense: radar sensitivity %u%%\n"), wanted);
    }
    else
    {
      appliedSensitivity = 0;
      sensitivityFailures++;
      DEBUG_PRINTF_P(PSTR("Presense: setting radar sensitivity failed (%u)\n"), sensitivityFailures);
    }
  }

  // ---------------------------------------------------------------- output

  // Only act when the desired state changes, so manual changes stick.
  void applyDesiredState(bool on)
  {
    if (haveDesiredState && on == lastDesiredState)
      return;
    haveDesiredState = true;
    lastDesiredState = on;

    if (on == (bri > 0))
      return;

    if (on)
    {
      if (nightActive && nightBrightness > 0)
      {
        briLastBeforeNight = briLast;
        nightBrightnessApplied = true;
        bri = nightBrightness;
      }
      else
      {
        bri = briLast > 0 ? briLast : 255;
      }
    }
    else
    {
      if (nightBrightnessApplied)
        briLast = briLastBeforeNight; // don't make the night brightness the new default
      else
        briLast = bri;
      nightBrightnessApplied = false;
      bri = 0;
    }
    stateUpdated(CALL_MODE_BUTTON);
  }

  void resync()
  {
    haveDesiredState = false; // next evaluation brings the strip in line with the sensors
  }

public:
  void setup() override
  {
    if (enabled)
      initSensors();
    initDone = true;
  }

  void loop() override
  {
    if (!enabled || !sensorsInitialized)
      return;

    updateNightMode();
    updatePresence();
    updateAmbientLight();

    if (!ready)
    {
      // wait for the first radar frame (or a timeout) so we don't flicker at boot
      if (radar.getLastSucessfulRead() == 0 && millis() - setupTime < STARTUP_GRACE_MS)
        return;
      ready = true;
    }

    updateRadarSensitivity();

    switch (mode)
    {
    case PM_RADAR_ONLY:
      applyDesiredState(humanPresent);
      break;
    case PM_LIGHT_ONLY:
      if (lightState == LIGHT_OK)
        applyDesiredState(dark);
      break; // light sensor unavailable: leave the strip alone
    case PM_RADAR_AND_LIGHT:
    default:
      // if the light sensor is dead, fall back to radar only
      applyDesiredState(humanPresent && (lightState == LIGHT_FAILED || dark));
      break;
    }
  }

  // ---------------------------------------------------------------- JSON API

  void addToJsonState(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    top[FPSTR(_radarTimeout)] = radarTimeout;
    top[FPSTR(_mode)] = FPSTR(_modes[mode]);
    top[FPSTR(_ambientLightThreshold)] = ambientLightThreshold;

    JsonObject night = top.createNestedObject(FPSTR(_night));
    night[FPSTR(_mode)] = FPSTR(_nightModes[nightMode]);
    night[F("active")] = nightActive;
    night[FPSTR(_start)] = formatTime(nightStart);
    night[FPSTR(_end)] = formatTime(nightEnd);
    night[FPSTR(_minMovement)] = nightMinMovement;
    night[FPSTR(_minDuration)] = nightMinDuration;
    night[FPSTR(_timeout)] = nightTimeout;
    night[FPSTR(_brightness)] = nightBrightness;
    night[FPSTR(_radarSensitivity)] = nightRadarSensitivity;
    top[FPSTR(_radarSensitivity)] = radarSensitivity;

    JsonObject status = top.createNestedObject(F("status"));
    status[FPSTR(_ambientLight)] = ambientLight;
    status[F("dark")] = dark;
    status[F("lightSensorOk")] = lightState == LIGHT_OK;
    status[F("present")] = humanPresent;
    status[F("radarOk")] = radarDataFresh();
    status[FPSTR(_radarStatus)] = FPSTR(radarStatusName(radar.getStatus()));
    status[FPSTR(_radarDistance)] = radar.getDistance();
    status[F("radarDisplacement")] = radar.getDisplacement();
    status[F("radarSensitivityApplied")] = appliedSensitivity;
    status[FPSTR(_radarLastSucessfulRead)] = radar.getLastSucessfulRead();
  }

  void readFromJsonState(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    if (top.isNull())
      return;

    bool wasEnabled = enabled;
    uint8_t oldMode = mode;
    getJsonValue(top[FPSTR(_enabled)], enabled);
    getJsonValue(top[FPSTR(_radarTimeout)], radarTimeout);
    getJsonValue(top[FPSTR(_ambientLightThreshold)], ambientLightThreshold);
    if (getJsonValue(top[FPSTR(_radarSensitivity)], radarSensitivity))
      radarSensitivity = clampSensitivity(radarSensitivity);
    if (!top[FPSTR(_mode)].isNull())
      mode = parseEnum(top[FPSTR(_mode)], _modes, NUM_MODES, mode);

    // night mode can be switched from the UI / Home Assistant:
    // {"Presense":{"nightMode":"ALWAYS"}} or {"Presense":{"night":{"mode":"OFF", ...}}}
    if (!top[F("nightMode")].isNull())
      nightMode = parseEnum(top[F("nightMode")], _nightModes, NUM_NIGHT_MODES, nightMode);
    JsonObject night = top[FPSTR(_night)];
    if (!night.isNull())
      readNightSettings(night);

    if (enabled && initDone)
      initSensors(); // no-op unless it was disabled at boot
    if (enabled != wasEnabled || mode != oldMode)
      resync();
  }

  void readNightSettings(JsonObject night)
  {
    if (!night[FPSTR(_mode)].isNull())
      nightMode = parseEnum(night[FPSTR(_mode)], _nightModes, NUM_NIGHT_MODES, nightMode);
    parseTime(night[FPSTR(_start)], nightStart);
    parseTime(night[FPSTR(_end)], nightEnd);
    getJsonValue(night[FPSTR(_minMovement)], nightMinMovement);
    getJsonValue(night[FPSTR(_minDuration)], nightMinDuration);
    getJsonValue(night[FPSTR(_timeout)], nightTimeout);
    getJsonValue(night[FPSTR(_brightness)], nightBrightness);
    if (getJsonValue(night[FPSTR(_radarSensitivity)], nightRadarSensitivity))
      nightRadarSensitivity = clampSensitivity(nightRadarSensitivity);
    if (nightMinMovement < 5)
      nightMinMovement = 5;
    applyMotionFilterSettings();
  }

  void addToJsonInfo(JsonObject &root) override
  {
    JsonObject user = root["u"];
    if (user.isNull())
      user = root.createNestedObject("u");

    // on/off toggle + mode selector
    String ui = F("<button class=\"btn btn-xs\" onclick=\"requestJson({");
    ui += FPSTR(_name);
    ui += F(":{enabled:");
    ui += enabled ? F("false") : F("true");
    ui += F("}});\"><i class=\"icons");
    ui += enabled ? F(" on") : F(" off");
    ui += F("\">&#xe08f;</i></button>");
    if (enabled)
    {
      ui += F(" <select class=\"sel-p\" style=\"width:auto\" onchange=\"requestJson({");
      ui += FPSTR(_name);
      ui += F(":{mode:this.value}});\">");
      static const char *const labels[NUM_MODES] = {"Radar + Light", "Radar only", "Light only"};
      for (uint8_t i = 0; i < NUM_MODES; i++)
      {
        ui += F("<option value=\"");
        ui += FPSTR(_modes[i]);
        ui += '"';
        if (mode == i)
          ui += F(" selected");
        ui += '>';
        ui += labels[i];
        ui += F("</option>");
      }
      ui += F("</select>");
    }
    JsonArray row = user.createNestedArray(FPSTR(_name));
    row.add(ui);

    if (!enabled)
      return;

    row = user.createNestedArray(F("Ambient light"));
    if (lightState == LIGHT_FAILED)
      row.add(F("sensor error"));
    else
    {
      row.add(roundf(ambientLight * 10) / 10);
      row.add(dark ? F(" lx (dark)") : F(" lx"));
    }

    row = user.createNestedArray(F("Radar"));
    if (!radarDataFresh())
      row.add(F("no data"));
    else
    {
      String s = FPSTR(radarStatusName(radar.getStatus()));
      s += F(" @ ");
      s += String(radar.getDistance(), 2);
      s += F(" m");
      row.add(s);
    }

    // night mode selector + state
    ui = F("<select class=\"sel-p\" style=\"width:auto\" onchange=\"requestJson({");
    ui += FPSTR(_name);
    ui += F(":{nightMode:this.value}});\">");
    static const char *const nightLabels[NUM_NIGHT_MODES] = {"Off", "Scheduled", "Always"};
    for (uint8_t i = 0; i < NUM_NIGHT_MODES; i++)
    {
      ui += F("<option value=\"");
      ui += FPSTR(_nightModes[i]);
      ui += '"';
      if (nightMode == i)
        ui += F(" selected");
      ui += '>';
      ui += nightLabels[i];
      ui += F("</option>");
    }
    ui += F("</select> ");
    if (nightActive)
      ui += F("active");
    else if (nightMode == NIGHT_SCHEDULE && !timeIsValid())
      ui += F("needs time (enable NTP)");
    else if (nightMode == NIGHT_SCHEDULE)
    {
      ui += formatTime(nightStart);
      ui += F("&ndash;");
      ui += formatTime(nightEnd);
    }
    row = user.createNestedArray(F("Night mode"));
    row.add(ui);

    uint16_t wanted = wantedSensitivity();
    if (wanted > 0)
    {
      row = user.createNestedArray(F("Radar sensitivity"));
      String s = String(wanted);
      s += '%';
      if (appliedSensitivity != wanted)
        s += sensitivityFailures >= SENSITIVITY_MAX_TRIES ? F(" (module not responding)") : F(" (applying)");
      row.add(s);
    }

    if (nightActive)
    {
      // live readout to help tune the sensitivity
      row = user.createNestedArray(F("Movement"));
      String s = String(radar.getDisplacement() * 100, 0);
      s += F(" / ");
      s += nightMinMovement;
      s += F(" cm");
      row.add(s);
    }
  }

  // ---------------------------------------------------------------- config

  void addToConfig(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    top[FPSTR(_mode)] = FPSTR(_modes[mode]);
    top[FPSTR(_radarTimeout)] = radarTimeout;
    top[FPSTR(_ambientLightThreshold)] = ambientLightThreshold;
    top[FPSTR(_ambientLightHysteresis)] = ambientLightHysteresis;
    JsonArray pins = top.createNestedArray(FPSTR(_pin));
    pins.add(radarPins[0]);
    pins.add(radarPins[1]);
    top[FPSTR(_radarSensitivity)] = radarSensitivity;

    JsonObject night = top.createNestedObject(FPSTR(_night));
    night[FPSTR(_mode)] = FPSTR(_nightModes[nightMode]);
    night[FPSTR(_start)] = formatTime(nightStart);
    night[FPSTR(_end)] = formatTime(nightEnd);
    night[FPSTR(_minMovement)] = nightMinMovement;
    night[FPSTR(_minDuration)] = nightMinDuration;
    night[FPSTR(_timeout)] = nightTimeout;
    night[FPSTR(_brightness)] = nightBrightness;
    night[FPSTR(_radarSensitivity)] = nightRadarSensitivity;
  }

  void appendConfigData() override
  {
    oappend(F("dd=addDD('Presense','mode');"));
    oappend(F("addO(dd,'Radar + Light','RADAR_AND_LIGHT');"));
    oappend(F("addO(dd,'Radar only','RADAR_ONLY');"));
    oappend(F("addO(dd,'Light only','LIGHT_ONLY');"));
    oappend(F("addInfo('Presense:radarTimeout',1,'ms');"));
    oappend(F("addInfo('Presense:ambientLightThreshold',1,'lx');"));
    oappend(F("addInfo('Presense:ambientLightHysteresis',1,'lx (prevents flicker near the threshold)');"));
    oappend(F("addInfo('Presense:pin[]',0,'','Radar RX');"));
    oappend(F("addInfo('Presense:pin[]',1,'','Radar TX');"));
    oappend(F("addInfo('Presense:radarSensitivity',1,'% (100 = factory, lower = less sensitive, 0 = leave module alone)');"));

    oappend(F("dd=addDD('Presense:night','mode');"));
    oappend(F("addO(dd,'Off','OFF');"));
    oappend(F("addO(dd,'Scheduled','SCHEDULE');"));
    oappend(F("addO(dd,'Always','ALWAYS');"));
    oappend(F("addInfo('Presense:night:start',1,'HH:MM (needs NTP time)');"));
    oappend(F("addInfo('Presense:night:end',1,'HH:MM');"));
    oappend(F("addInfo('Presense:night:minMovement',1,'cm (higher = less sensitive)');"));
    oappend(F("addInfo('Presense:night:minDuration',1,'ms (higher = less sensitive)');"));
    oappend(F("addInfo('Presense:night:timeout',1,'ms');"));
    oappend(F("addInfo('Presense:night:brightness',1,'0-255, 0 = normal brightness');"));
    oappend(F("addInfo('Presense:night:radarSensitivity',1,'% radar sensitivity at night (0 = same as day)');"));
  }

  bool readFromConfig(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    if (top.isNull())
      return false;

    int8_t oldPins[2] = {radarPins[0], radarPins[1]};
    uint8_t oldMode = mode;
    bool wasEnabled = enabled;

    bool complete = true;
    complete &= getJsonValue(top[FPSTR(_enabled)], enabled);
    // mode is stored as a string ("RADAR_ONLY"); older builds read it as an int and lost it on reboot
    if (top[FPSTR(_mode)].isNull())
      complete = false;
    else
      mode = parseEnum(top[FPSTR(_mode)], _modes, NUM_MODES, PM_RADAR_AND_LIGHT);
    complete &= getJsonValue(top[FPSTR(_radarTimeout)], radarTimeout);
    complete &= getJsonValue(top[FPSTR(_ambientLightThreshold)], ambientLightThreshold);
    complete &= getJsonValue(top[FPSTR(_ambientLightHysteresis)], ambientLightHysteresis, 5.0f);
    complete &= getJsonValue(top[FPSTR(_pin)][0], radarPins[0], (int8_t)18);
    complete &= getJsonValue(top[FPSTR(_pin)][1], radarPins[1], (int8_t)19);
    complete &= getJsonValue(top[FPSTR(_radarSensitivity)], radarSensitivity, (uint16_t)100);
    radarSensitivity = clampSensitivity(radarSensitivity);
    if (ambientLightHysteresis < 0)
      ambientLightHysteresis = 0;

    JsonObject night = top[FPSTR(_night)];
    if (night.isNull())
      complete = false; // config from an older build: write the night defaults
    else
      readNightSettings(night);

    if (initDone)
    {
      // settings saved from the UI: re-init the radar if its pins changed
      if (sensorsInitialized && (radarPins[0] != oldPins[0] || radarPins[1] != oldPins[1]))
      {
        int8_t newPins[2] = {radarPins[0], radarPins[1]};
        radarPins[0] = oldPins[0];
        radarPins[1] = oldPins[1];
        endRadar();
        radarPins[0] = newPins[0];
        radarPins[1] = newPins[1];
        beginRadar();
      }
      if (enabled)
        initSensors(); // no-op unless it was disabled at boot
      if (mode != oldMode || enabled != wasEnabled)
        resync();
    }

    return complete;
  }
};

const char PresenseUsermod::_name[] PROGMEM = "Presense";
const char PresenseUsermod::_enabled[] PROGMEM = "enabled";
const char PresenseUsermod::_radarTimeout[] PROGMEM = "radarTimeout";
const char PresenseUsermod::_mode[] PROGMEM = "mode";
const char PresenseUsermod::_ambientLightThreshold[] PROGMEM = "ambientLightThreshold";
const char PresenseUsermod::_ambientLightHysteresis[] PROGMEM = "ambientLightHysteresis";
const char PresenseUsermod::_ambientLight[] PROGMEM = "ambientLight";
const char PresenseUsermod::_radarStatus[] PROGMEM = "radarStatus";
const char PresenseUsermod::_radarDistance[] PROGMEM = "radarDistance";
const char PresenseUsermod::_radarLastSucessfulRead[] PROGMEM = "radarLastSucessfulRead";
const char PresenseUsermod::_pin[] PROGMEM = "pin";
const char PresenseUsermod::_night[] PROGMEM = "night";
const char PresenseUsermod::_start[] PROGMEM = "start";
const char PresenseUsermod::_end[] PROGMEM = "end";
const char PresenseUsermod::_minMovement[] PROGMEM = "minMovement";
const char PresenseUsermod::_minDuration[] PROGMEM = "minDuration";
const char PresenseUsermod::_timeout[] PROGMEM = "timeout";
const char PresenseUsermod::_brightness[] PROGMEM = "brightness";
const char PresenseUsermod::_radarSensitivity[] PROGMEM = "radarSensitivity";
const char *const PresenseUsermod::_modes[] PROGMEM = {"RADAR_AND_LIGHT", "RADAR_ONLY", "LIGHT_ONLY"};
const char *const PresenseUsermod::_nightModes[] PROGMEM = {"OFF", "SCHEDULE", "ALWAYS"};
const char *const PresenseUsermod::_radarStatuses[] PROGMEM = {"HUMAN_ABSENT", "HUMAN_MOVING", "HUMAN_PRESENT"};

static PresenseUsermod presense_usermod;
REGISTER_USERMOD(presense_usermod);
