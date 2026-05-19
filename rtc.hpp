#include <Arduino.h>
#include <Wire.h>
#include <RTClib.h>

// The DS3231 provides both the time and a temperature in Celsius.
// TODO: Create accessor functions or wrapper classes
// instead of relying on `inline` declarations.
inline RTC_DS3231 rtc;
inline DateTime now;
inline int nowSkips;
inline SemaphoreHandle_t nowMutex;
inline float degCelsius;
inline int degCelsiusSkips;
inline SemaphoreHandle_t degCelsiusMutex;
inline SemaphoreHandle_t i2cMutex;

void setupRTC(int sdaPin, int sclPin);
void TaskRTC(void *pvParameters);
void TaskRTCTemperature(void *pvParameters);
