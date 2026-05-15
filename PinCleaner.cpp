#include "PinCleaner.hpp"

unsigned long PinCleaner::getDeadTime()
{
  return _deadTime;
}

bool PinCleaner::getLast()
{
  bool state;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    state = _lastCommit.state;
    xSemaphoreGive(_mu);
  }
  return state;
}

void PinCleaner::setDeadTime(unsigned long deadTime)
{
  _deadTime = deadTime;
}

// _read returns the first changed state of a pin after it has settled.
// This debounces the signal.
bool PinCleaner::_read()
{
  unsigned long now_ms;
  unsigned long last_ts;
  bool state = digitalRead(_lastCommit.pin);

  if (state == _lastCommit.state) {
    return state;
  }
  // Serial.printf("Pin %d changed\n", _lastCommit.pin);

  last_ts = _lastChange.ts;
  now_ms = millis();
  if (_lastChange.state != state) {
    _lastChange.ts = now_ms;
    _lastChange.state = state;
  }
  if (now_ms - last_ts < _deadTime) { // signal not settled
    // Serial.printf("Pin %d debouncing, last ts at %d, now %d\n", _lastCommit.pin, now_ms - last_ts, state);
    return _lastCommit.state;
  }

  // Got a change after the deadTime!
  // Serial.printf("Pin %d committing, now %d\n", _lastCommit.pin, state);
  _lastCommit = _lastChange;
  return state;
}

bool PinCleaner::read()
{
  bool prev;
  bool current;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    prev = _lastCommit.state;
    current = _read();
    _changed = prev != current;
    if (_changed) {
      _fell = prev && !current;
      _rose = !prev && current;
    }
    xSemaphoreGive(_mu);
  }
  return current;
}

bool PinCleaner::changed()
{
  bool state;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    state = _changed;
    _changed = _fell = _rose = false;
    xSemaphoreGive(_mu);
  }
  return state;
}

bool PinCleaner::fell()
{
  bool state;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    state = _fell;
    _changed = _fell = _rose = false;
    xSemaphoreGive(_mu);
  }
  return state;
}

bool PinCleaner::rose()
{
  bool state;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    state = _rose;
    _changed = _fell = _rose = false;
    xSemaphoreGive(_mu);
  }
  return state;
}

void PinCleaner::begin(int pin, unsigned long deadTime)
{
  pinMode(pin, INPUT_PULLUP);

  setDeadTime(deadTime);
  _lastCommit.pin = pin;
  _lastCommit.ts = millis();
  _lastCommit.state = digitalRead(pin);

  _lastChange = _lastCommit;
  _changed = _fell = !_lastCommit.state;
  _rose = true;
  _mu = xSemaphoreCreateMutex();
}
