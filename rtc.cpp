#include "./rtc.hpp"

// validTime checks whether dt is a sane value.
// It may be insane if the I2C bus is misconfigured or mis-wired,
// or if the RTC was left in a weird state.
bool validTime(DateTime dt) {
  return dt.year() > 2000
         && dt.month() <= 12
         && dt.day() <= 30
         && dt.hour() < 24
         && dt.minute() < 60
         && dt.second() < 60;
}

void setupRTC(int sdaPin, int sclPin) {
  char timeBuf[24];

  Serial.println("Starting RTC....");
  Wire.begin(sdaPin, sclPin);
  // delay(100); // Wait for the lines to stabilize
  if (!rtc.begin()) {
    Serial.println("Couldn't find the RTC");
    while (1)
      ;
  }

  DateTime compileTime = DateTime(F(__DATE__), F(__TIME__));

  // Set the RTC to the current time on Arduino
  if (rtc.lostPower()) {
    Serial.println("Power was interrupted. Setting the date to " __DATE__ " " __TIME__);
    rtc.adjust(compileTime);
  }
  now = rtc.now();
  while (!validTime(now)) {
    sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
    Serial.println(timeBuf);
    Serial.println("Invalid time. Setting the date to " __DATE__ " " __TIME__);
    rtc.adjust(compileTime);
    now = rtc.now();
  }

  while (!validTime(now) || now < compileTime) {
    sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
    Serial.println(timeBuf);
    Serial.println("RTC had a time prior to compile time. Setting the date to " __DATE__ " " __TIME__);
    rtc.adjust(compileTime);
    now = rtc.now();
  }
    
  // Print date and time information
  sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
          now.year(), now.month(), now.day(),
          now.hour(), now.minute(), now.second());
  Serial.println(timeBuf);


  nowMutex = xSemaphoreCreateMutex();
  degCelsiusMutex = xSemaphoreCreateMutex();
  i2cMutex = xSemaphoreCreateMutex();
  Serial.println("RTC ready");
}

DateTime rtcNow() {
  DateTime dt;
  if (xSemaphoreTake(i2cMutex, portMAX_DELAY)) {
    dt = rtc.now();
    xSemaphoreGive(i2cMutex);
  }
  return dt;
}

float rtcTemperature() {
  float temp;
  if (xSemaphoreTake(i2cMutex, portMAX_DELAY)) {
    temp = rtc.getTemperature();
    xSemaphoreGive(i2cMutex);
  }
  return temp;
}

void TaskRTC(void *pvParameters) {
  (void)pvParameters;
  int lastSec;
  DateTime next;
  char timeBuf[24];
  int skips = 0;

  // Serial.println("> Starting clock");
  while (!validTime((next = rtcNow()))) vTaskDelay(pdMS_TO_TICKS(5));
  lastSec = next.second();
  if (xSemaphoreTake(nowMutex, portMAX_DELAY)) {
    now = next;
    xSemaphoreGive(nowMutex);
  }

  for (;;) {
    skips = 0;
    while (!validTime((next = rtcNow())) || next.second() == lastSec) {
      skips += 5;
      vTaskDelay(pdMS_TO_TICKS(5));
    }

    lastSec = next.second();
    if (xSemaphoreTake(nowMutex, portMAX_DELAY)) {
      now = next;
      nowSkips = skips;
      xSemaphoreGive(nowMutex);
    }

    vTaskDelay(pdMS_TO_TICKS(975));
  }
}

void TaskRTCTemperature(void *pvParameters) {
  (void)pvParameters;

  float next;
  int skips;

  for (;;) {
    next = rtcTemperature();
    skips = 0;
    while (next < -100.0 || next > 100.0) {  // try again if insane value
      vTaskDelay(pdMS_TO_TICKS(100));
      next = rtcTemperature();
      skips++;
    }
    if (xSemaphoreTake(degCelsiusMutex, portMAX_DELAY)) {
      degCelsius = next;
      degCelsiusSkips = skips;
      xSemaphoreGive(degCelsiusMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(60000));  // 60s seems to be the update period of the chip.
  }
}
