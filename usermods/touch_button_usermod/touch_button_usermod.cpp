#include "wled.h"
#include <functional>

/*
 * TouchButtons usermod
 *
 * Four capacitive touch modules (e.g. TTP223, active HIGH):
 *   power      click: toggle on/off             long press: reboot
 *   dimmer     click: brightness -25            long press: minimum brightness
 *   brighter   click: brightness +25            long press: full brightness
 *   effect     click: next favourite effect     long press: load boot preset
 *
 * Default pins: power 27, dimmer 26, brighter 25, effect 33 (configurable).
 */

class TouchButton
{
private:
  static constexpr unsigned long DEBOUNCE_MS = 75;
  static constexpr unsigned long LONG_PRESS_MS = 1000;

  int8_t pin = -1;
  bool stableState = false;  // debounced state (true = touched)
  bool lastRawState = false;
  unsigned long lastRawChange = 0;
  unsigned long pressedAt = 0;
  bool longPressFired = false;
  std::function<void()> onClick;
  std::function<void()> onLongPress;

public:
  void begin(int8_t gpio, std::function<void()> click, std::function<void()> longPress)
  {
    pin = gpio;
    onClick = click;
    onLongPress = longPress;
    if (pin < 0)
      return;
    pinMode(pin, INPUT);
    stableState = lastRawState = digitalRead(pin) == HIGH;
    lastRawChange = millis();
    longPressFired = stableState; // ignore a touch that is already active at boot
  }

  void end() { pin = -1; }

  void run()
  {
    if (pin < 0)
      return;

    unsigned long now = millis();
    bool raw = digitalRead(pin) == HIGH;
    if (raw != lastRawState)
    {
      lastRawState = raw;
      lastRawChange = now;
    }

    // accept a new state only once it has been stable for DEBOUNCE_MS
    if (raw != stableState && now - lastRawChange >= DEBOUNCE_MS)
    {
      stableState = raw;
      if (stableState)
      {
        pressedAt = now;
        longPressFired = false;
      }
      else if (!longPressFired && onClick)
      {
        onClick(); // released before the long-press delay
      }
    }

    if (stableState && !longPressFired && now - pressedAt >= LONG_PRESS_MS)
    {
      longPressFired = true;
      if (onLongPress)
        onLongPress();
    }
  }
};

class TouchButtonUsermod : public Usermod
{
private:
  static constexpr uint8_t NUM_BUTTONS = 4;
  static constexpr uint8_t BRIGHTNESS_STEP = 25;

  bool enabled = true;
  bool initDone = false;
  int8_t pins[NUM_BUTTONS] = {27, 26, 25, 33}; // power, dimmer, brighter, effect
  bool pinAllocated[NUM_BUTTONS] = {false};
  TouchButton buttons[NUM_BUTTONS];

  // favourite effects cycled by the effect button
  static constexpr uint8_t favoriteEffects[] = {
      FX_MODE_COLORTWINKLE, FX_MODE_PIXELWAVE, FX_MODE_PLASMOID, FX_MODE_RAINBOW_CYCLE,
      FX_MODE_GRAVCENTRIC, FX_MODE_METEOR, FX_MODE_STARBURST, FX_MODE_RIPPLEPEAK};
  uint8_t currentFavoriteEffectIndex = 0;

  static const char _name[];
  static const char _enabled[];
  static const char _pin[];

  void setBrightness(uint8_t value)
  {
    if (bri == value)
      return;
    bri = value;
    stateUpdated(CALL_MODE_BUTTON);
  }

  void stepBrightness(int delta)
  {
    if (bri == 0)
      return; // strip is off; use the power button
    setBrightness(constrain((int)bri + delta, 1, 255));
  }

  void toggleStrip()
  {
    toggleOnOff();
    stateUpdated(CALL_MODE_BUTTON);
  }

  void nextFavoriteEffect()
  {
    effectCurrent = favoriteEffects[currentFavoriteEffectIndex];
    currentFavoriteEffectIndex = (currentFavoriteEffectIndex + 1) % (sizeof(favoriteEffects) / sizeof(favoriteEffects[0]));
    stateChanged = true;
    colorUpdated(CALL_MODE_BUTTON);
  }

  void loadBootPreset()
  {
    applyPreset(bootPreset > 0 ? bootPreset : 1, CALL_MODE_BUTTON_PRESET);
  }

  void allocatePins()
  {
    for (uint8_t i = 0; i < NUM_BUTTONS; i++)
    {
      pinAllocated[i] = pins[i] >= 0 && PinManager::allocatePin(pins[i], false, PinOwner::UM_Unspecified);
      if (pins[i] >= 0 && !pinAllocated[i])
        DEBUG_PRINTF_P(PSTR("TouchButtons: GPIO %d unavailable\n"), pins[i]);
    }

    auto pinOrNone = [this](uint8_t i) -> int8_t { return pinAllocated[i] ? pins[i] : -1; };
    buttons[0].begin(pinOrNone(0), [this]() { toggleStrip(); }, []() { doReboot = true; });
    buttons[1].begin(pinOrNone(1), [this]() { stepBrightness(-BRIGHTNESS_STEP); }, [this]() { if (bri) setBrightness(1); });
    buttons[2].begin(pinOrNone(2), [this]() { stepBrightness(BRIGHTNESS_STEP); }, [this]() { if (bri) setBrightness(255); });
    buttons[3].begin(pinOrNone(3), [this]() { nextFavoriteEffect(); }, [this]() { loadBootPreset(); });
  }

  void deallocatePins()
  {
    for (uint8_t i = 0; i < NUM_BUTTONS; i++)
    {
      buttons[i].end();
      if (pinAllocated[i])
        PinManager::deallocatePin(pins[i], PinOwner::UM_Unspecified);
      pinAllocated[i] = false;
    }
  }

public:
  void setup() override
  {
    if (enabled)
      allocatePins();
    initDone = true;
  }

  void loop() override
  {
    if (!enabled)
      return;
    for (auto &b : buttons)
      b.run();
  }

  void addToJsonState(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
  }

  void readFromJsonState(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    if (top.isNull())
      return;
    bool wasEnabled = enabled;
    getJsonValue(top[FPSTR(_enabled)], enabled);
    if (initDone && enabled != wasEnabled)
    {
      if (enabled)
        allocatePins();
      else
        deallocatePins();
    }
  }

  void addToConfig(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    JsonArray p = top.createNestedArray(FPSTR(_pin));
    for (auto pin : pins)
      p.add(pin);
  }

  void appendConfigData() override
  {
    static const char *const labels[NUM_BUTTONS] = {"Power", "Dimmer", "Brighter", "Effect"};
    char buf[80];
    for (uint8_t i = 0; i < NUM_BUTTONS; i++)
    {
      snprintf_P(buf, sizeof(buf), PSTR("addInfo('TouchButtons:pin[]',%d,'','%s');"), i, labels[i]);
      oappend(buf);
    }
  }

  bool readFromConfig(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    if (top.isNull())
      return false;

    bool wasEnabled = enabled;
    int8_t oldPins[NUM_BUTTONS];
    memcpy(oldPins, pins, sizeof(pins));

    bool complete = getJsonValue(top[FPSTR(_enabled)], enabled);
    static constexpr int8_t defaults[NUM_BUTTONS] = {27, 26, 25, 33};
    for (uint8_t i = 0; i < NUM_BUTTONS; i++)
      complete &= getJsonValue(top[FPSTR(_pin)][i], pins[i], defaults[i]); // older configs have no pins: use defaults

    if (initDone && (enabled != wasEnabled || memcmp(oldPins, pins, sizeof(pins)) != 0))
    {
      // settings changed from the UI: release the old pins and claim the new ones
      int8_t newPins[NUM_BUTTONS];
      memcpy(newPins, pins, sizeof(pins));
      memcpy(pins, oldPins, sizeof(pins));
      deallocatePins();
      memcpy(pins, newPins, sizeof(pins));
      if (enabled)
        allocatePins();
    }
    return complete;
  }
};

constexpr uint8_t TouchButtonUsermod::favoriteEffects[];
const char TouchButtonUsermod::_name[] PROGMEM = "TouchButtons";
const char TouchButtonUsermod::_enabled[] PROGMEM = "enabled";
const char TouchButtonUsermod::_pin[] PROGMEM = "pin";

static TouchButtonUsermod touch_button_usermod;
REGISTER_USERMOD(touch_button_usermod);
