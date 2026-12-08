#include "wled.h"

/*
 * BurnInProtection usermod
 *
 * Electrical noise on the data line can latch random pixels on while the strip
 * is "off". While the strip is off, this periodically re-sends the (all-black)
 * frame so any stray pixels get cleared.
 */

class BurnInProtection : public Usermod
{
private:
  bool enabled = true;
  unsigned long resetLedDelay = 600000; // ms between refreshes while off
  unsigned long resetLedTimer = 0;

  static const char _name[];
  static const char _enabled[];
  static const char _resetLedDelay[];

  static bool stripIsOff() { return bri == 0 && strip.getBrightness() == 0; }

public:
  void setup() override { resetLedTimer = millis(); }

  void loop() override
  {
    if (!enabled)
      return;

    if (!stripIsOff())
    {
      resetLedTimer = millis(); // count the interval from when the strip went off
      return;
    }

    if (millis() - resetLedTimer > resetLedDelay && !strip.isUpdating())
    {
      strip.show();
      resetLedTimer = millis();
    }
  }

  void addToJsonState(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    top[FPSTR(_resetLedDelay)] = resetLedDelay;
  }

  void readFromJsonState(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    if (top.isNull())
      return;
    getJsonValue(top[FPSTR(_enabled)], enabled);
    getJsonValue(top[FPSTR(_resetLedDelay)], resetLedDelay);
  }

  void addToConfig(JsonObject &root) override
  {
    JsonObject top = root.createNestedObject(FPSTR(_name));
    top[FPSTR(_enabled)] = enabled;
    top[FPSTR(_resetLedDelay)] = resetLedDelay;
  }

  void appendConfigData() override
  {
    oappend(F("addInfo('BurnInProtection:resetLedDelay',1,'ms (refresh interval while off)');"));
  }

  bool readFromConfig(JsonObject &root) override
  {
    JsonObject top = root[FPSTR(_name)];
    bool complete = !top.isNull();
    complete &= getJsonValue(top[FPSTR(_enabled)], enabled);
    complete &= getJsonValue(top[FPSTR(_resetLedDelay)], resetLedDelay);
    if (resetLedDelay < 1000)
      resetLedDelay = 1000;
    return complete;
  }
};

const char BurnInProtection::_name[] PROGMEM = "BurnInProtection";
const char BurnInProtection::_enabled[] PROGMEM = "enabled";
const char BurnInProtection::_resetLedDelay[] PROGMEM = "resetLedDelay";

static BurnInProtection burn_in_protection;
REGISTER_USERMOD(burn_in_protection);
