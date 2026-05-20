#include <Arduino.h>
#include <Wire.h>
#include <RTClib.h>

typedef struct ClockStatus_t {
  DateTime now;
  int nowSkips;
} ClockStatus_t;

typedef struct ThermometerStatus_t {
  float degCelsius;
  int degCelsiusSkips;
} ThermometerStatus_t;

// Ds3231 provides both the time and a temperature in Celsius.
class Ds3231 {
 public:
  void begin(int sdaPin, int sclPin);

  static void TaskClock(void *pvParameters /* (*Ds3231) */);
  static void TaskThermometer(void *pvParameters /* (*Ds3231) */);

  // clock gets the last time info set by TaskTime.
  ClockStatus_t clock();
  // thermometer gets the last temperature info set by TaskThermometer.
  ThermometerStatus_t thermometer();

 protected:
  // getTime talks on I2C to get the time.
  DateTime getTime();

  // getTemperature talks on I2C to get the temperature.
  float getTemperature();

  RTC_DS3231 chip;
  SemaphoreHandle_t i2cMu;

  ClockStatus_t clockStatus;
  SemaphoreHandle_t nowMu;

  ThermometerStatus_t thermometerStatus;
  SemaphoreHandle_t degCelsiusMu;


  static bool validTime(DateTime dt);
};
