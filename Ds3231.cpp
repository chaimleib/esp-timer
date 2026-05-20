#include "./Ds3231.hpp"

// validTime checks whether dt is a sane value.
// It may be insane if the I2C bus is misconfigured or mis-wired,
// or if the RTC was left in a weird state.
bool Ds3231::validTime(DateTime dt) {
  return dt.year() > 2000
         && dt.month() <= 12
         && dt.day() <= 30
         && dt.hour() < 24
         && dt.minute() < 60
         && dt.second() < 60;
}

void Ds3231::begin(int sdaPin, int sclPin) {
  char timeBuf[24];
  DateTime now;

  Serial.println("Starting RTC....");
  Wire.begin(sdaPin, sclPin);
  // delay(100); // Wait for the lines to stabilize
  if (!chip.begin()) {
    Serial.println("Couldn't find the RTC");
    while (1)
      ;
  }

  // Set the RTC to compileTime if the chip time is likely wrong.
  // In my tests, the reading was often corrupted,
  // hence the rigorous checking of the time reading.
  // It seems that the I2C lines are noisy at the beginning -
  // I wonder if it's the display's fault?
  DateTime compileTime = DateTime(F(__DATE__), F(__TIME__));

  if (chip.lostPower()) {
    Serial.println("Power was interrupted. Setting the date to " __DATE__ " " __TIME__);
    chip.adjust(compileTime);
  }
  now = chip.now();
  while (!validTime(now)) {
    sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
    Serial.println(timeBuf);
    Serial.println("Invalid time. Setting the date to " __DATE__ " " __TIME__);
    chip.adjust(compileTime);
    now = chip.now();
  }

  while (!validTime(now) || now < compileTime) {
    sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());
    Serial.println(timeBuf);
    Serial.println("RTC had a time prior to compile time. Setting the date to " __DATE__ " " __TIME__);
    chip.adjust(compileTime);
    now = chip.now();
  }
    
  // Print date and time information
  sprintf(timeBuf, "%-4d-%02d-%02d %d:%02d:%02d",
          now.year(), now.month(), now.day(),
          now.hour(), now.minute(), now.second());
  Serial.println(timeBuf);

  // Set the initial clockStatus
  clockStatus.now = now;
  clockStatus.nowSkips = 0;

  
  // Set the initial temperature
  // Unlike the time, memory state doesn't affect this reading,
  // so a one-shot I2C conversation should be good enough.
  thermometerStatus.degCelsius = chip.getTemperature();
  thermometerStatus.degCelsiusSkips = 0;

  // Initialize the mutexes
  nowMu = xSemaphoreCreateMutex();
  degCelsiusMu = xSemaphoreCreateMutex();
  i2cMu = xSemaphoreCreateMutex();

  Serial.println("RTC ready");
}

DateTime Ds3231::getTime() {
  DateTime dt;
  if (xSemaphoreTake(i2cMu, portMAX_DELAY)) {
    dt = chip.now();
    xSemaphoreGive(i2cMu);
  }
  return dt;
}

ClockStatus_t Ds3231::clock() {
  ClockStatus_t s;
  if (xSemaphoreTake(nowMu, portMAX_DELAY)) {
    s = clockStatus;
    xSemaphoreGive(nowMu);
  }
  return s;
}

float Ds3231::getTemperature() {
  float temp;
  if (xSemaphoreTake(i2cMu, portMAX_DELAY)) {
    temp = chip.getTemperature();
    xSemaphoreGive(i2cMu);
  }
  return temp;
}

ThermometerStatus_t Ds3231::thermometer() {
  ThermometerStatus_t s;
  if (xSemaphoreTake(degCelsiusMu, portMAX_DELAY)) {
    s = thermometerStatus;
    xSemaphoreGive(degCelsiusMu);
  }
  return s;
}

void Ds3231::TaskClock(void *pvParameters) {
  Ds3231 *rtc = (Ds3231 *)pvParameters;
  int lastSec;
  DateTime next;
  char timeBuf[24];
  int skips = 0;

  while (!validTime((next = rtc->getTime()))) vTaskDelay(pdMS_TO_TICKS(5));
  lastSec = next.second();
  if (xSemaphoreTake(rtc->nowMu, portMAX_DELAY)) {
    rtc->clockStatus.now = next;
    rtc->clockStatus.nowSkips = 0;
    xSemaphoreGive(rtc->nowMu);
  }

  for (;;) {
    skips = 0;
    while (!validTime((next = rtc->getTime())) || next.second() == lastSec) {
      skips += 5;
      vTaskDelay(pdMS_TO_TICKS(5));
    }

    lastSec = next.second();
    if (xSemaphoreTake(rtc->nowMu, portMAX_DELAY)) {
      rtc->clockStatus.now = next;
      rtc->clockStatus.nowSkips = skips;
      xSemaphoreGive(rtc->nowMu);
    }

    vTaskDelay(pdMS_TO_TICKS(975));
  }
}

void Ds3231::TaskThermometer(void *pvParameters) {
  Ds3231 *rtc = (Ds3231 *)pvParameters;

  float next;
  int skips;

  for (;;) {
    next = rtc->getTemperature();
    skips = 0;
    while (next < -100.0 || next > 100.0) {  // try again if insane value
      vTaskDelay(pdMS_TO_TICKS(100));
      next = rtc->getTemperature();
      skips++;
    }
    if (xSemaphoreTake(rtc->degCelsiusMu, portMAX_DELAY)) {
      rtc->thermometerStatus.degCelsius = next;
      rtc->thermometerStatus.degCelsiusSkips = skips;
      xSemaphoreGive(rtc->degCelsiusMu);
    }
    vTaskDelay(pdMS_TO_TICKS(60000));  // 60s seems to be the update period of the chip.
  }
}
