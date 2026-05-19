#include "./Brightness.hpp"

void Brightness::increase(int amount)
{
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    if (amount == 0) amount = _incAmount;
    _next += amount;
    if (_next < 0) _next = 0;
    if (_next > _curve.fadeSteps) _next = _curve.fadeSteps;
    xSemaphoreGive(_mu);
  }
}

void Brightness::decrease(int amount)
{
  increase(amount ? -amount : -_incAmount);
}

void Brightness::set(int level)
{
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    if (level < 0) {
      _next = 0;
    } else if (level > _curve.fadeSteps) {
      _next = _curve.fadeSteps;
    } else {
      _next = level;
    }
    xSemaphoreGive(_mu);
  }
}

int Brightness::get()
{
  int level = 0;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    level = _current;
    xSemaphoreGive(_mu);
  }
  return level;
}

BrightnessPair_t Brightness::getCurrent()
{
  BrightnessPair_t current;
  current.level = get();
  current.dutyCycle = _dutyCycle(current.level);
  return current;
}

BrightnessPair_t Brightness::getNext()
{
  BrightnessPair_t next;
  int level = 0;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    next.level = _next;
    xSemaphoreGive(_mu);
  }
  next.dutyCycle = _dutyCycle(next.level);
  return next;
}

int Brightness::_signOfDelta(int32_t a, int32_t b)
{
  if (a == b) {
    return 0;
  } else if (b < a) {
    return -1;
  } else {
    return 1;
  }
}

// _dutyCycle evaluates the curve at the given level.
// The curve shape is mostly an exponential.
// See the `begin()` method for details about what the tuning parameters do.
uint32_t Brightness::_dutyCycle(int level)
{
  if (level <= 0) return 0;
  int32_t maxValue = (0x1 << _curve.res) - 1;
  if (level >= 100) return maxValue;

  float frac = (float)(level) / _curve.fadeSteps; // ranges 0.0 to 1.0
  float inner = pow(frac, _curve.gamma); // ranges 0.0 - 1.0
  float outer = 0;
  float maxOuter = 0;
  if (_curve.base > 1) {
    outer = pow(_curve.base, inner) - 1.0; // ranges 0.0 - maxOuter
    maxOuter = _curve.base - 1.0;
  } else {
    outer = inner;
    maxOuter = 1.0;
  }
  float linear = _curve.slopeAdjust * level; // adjust so overall slope ~= 1 at zero level
  int32_t raw = (linear - frac * linear) + (maxValue * outer / maxOuter);
  if (raw < 0) {
    return 0;
  } else if (raw > maxValue) {
    return maxValue;
  }
  return raw;
}

// updatePWM is expected to be called at a fixed frequency.
// It adjusts the current brightness level by 1 step in the required direction,
// and then returns the instantaneous values
// of the level and the dutyCycle in a BrightnessPair_t.
BrightnessPair_t Brightness::updatePWM() {
  int dir = 0;
  BrightnessPair_t current;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    dir = _signOfDelta(_current, _next);
    current.level = (_current += dir);
    xSemaphoreGive(_mu);
  }
  if (dir != 0) {
    current.dutyCycle = _dutyCycle(current.level);
    ledcWrite(_pin, current.dutyCycle);
  }
  return current;
}

void Brightness::setCurve(BrightnessCurve_t curve)
{
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    _curve = curve;
    xSemaphoreGive(_mu);
  }
}

BrightnessCurve_t Brightness::getCurve()
{
  BrightnessCurve_t curve;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    curve = _curve;
    xSemaphoreGive(_mu);
  }
  return curve;
}

BrightnessStatus_t Brightness::getStatus()
{
  BrightnessStatus_t status;
  if (xSemaphoreTake(_mu, portMAX_DELAY)) {
    status.pin = _pin;
    status.freq = _freq;
    status.current = _current;
    status.currentRaw = _dutyCycle(_current);
    status.next = _next;
    status.nextRaw = _dutyCycle(_next);
    status.incAmount = _incAmount;
    status.curve = _curve;
    xSemaphoreGive(_mu);
  }
  return status;
}

void Brightness::begin(
  int pin,
  int level,
  int fadeSteps,
  int incAmount,
  int freq,
  int res,
  float base,
  float gamma,
  float slopeAdjust
)
{
  _pin = pin;
  _freq = freq;
  _current = _next = level;
  _incAmount = incAmount;
  _curve.fadeSteps = fadeSteps;
  _curve.res = res;
  _curve.base = base;
  _curve.gamma = gamma;
  _curve.slopeAdjust = slopeAdjust;
  _mu = xSemaphoreCreateMutex();

  ledcAttach(_pin, freq, _curve.res);
  updatePWM();
}
