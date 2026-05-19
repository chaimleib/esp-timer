#include <math.h>
#include <Arduino.h>

typedef struct BrightnessCurve_t {
  int fadeSteps;
  int res;
  float base;
  float gamma;
  float slopeAdjust;
} BrightnessCurve_t;

typedef struct BrightnessPair_t {
  int level; // ranges from 0 to _curve.fadeSteps
  uint32_t dutyCycle; // = _dutyCycle(level)
} BrightnessPair_t;

typedef struct BrightnessStatus_t {
  BrightnessCurve_t curve;
  int pin;
  int freq;
  int current;
  uint32_t currentRaw;
  int next;
  uint32_t nextRaw;
  int incAmount;
} BrightnessStatus_t;

class Brightness
{
 public:
// begin() sets up the Brightness controller.
//
// The `pin` is the pin number which will be driven via PWM.
//
// The initial `level` is an int between 0 and `fadeSteps`,
// where if `level == fadeSteps`, a 100% duty cycle is applied.
//
// The `incAmount` is the default amount by which `level` will change
// if the `increase()` or `decrease()` methods are called with no arguments.
//
// The `freq` is the PWM frequency.
//
// The `res` is how many bits of resolution the PWM should use.
// Some PWM controllers oly allow 8 bits, while others use up to 16;
// consult your datasheet.
//
// # Tuning the curve
//
// The remaining parameters are for tuning the exponential duty cycle curve,
// by which we convert a `level` between 0 and `fadeSteps`
// into a `_dutyCycle` value.
//
// We use a mostly exponential curve rather than a simple linear mapping,
// since the human eye perceives brightness on roughly a logarithmic scale.
// If we didn't, most of the brightness change would happen
// in a small part of the adjustment range,
// leaving the rest of the range mostly useless.
// We want equal changes in level near, say, 10%, to result
// in equal changes in perceived brightness as near 90%.
//
// If we ignore some details,
// the basic shape of our curve is like this:
//
//   _dutyCycle(level) ~= maxValue * (base^frac) / base
//   where
//   frac = level / fadeSteps
//   maxValue = 2^res - 1
//
// It is an important feature that `_dutyCycle(0) = 0`,
// and `_dutyCycle(fadeSteps) = maxValue`.
// Note also that `frac` ranges from 0 to 1,
// as `level` varies from 0 to `fadeSteps`.
// Likewise, `(base^frac) / base` ranges from 0 to 1.
// These features will continue to be true as we refine the curve.
//
// ## The `base` parameter
//
// The `base` parameter controls the intensity of the curve.
// The minimum value is 1, at which point there is no curvature,
// and the _dutyCycle varies completely linearly (via a special case).
// Higher values make the curve steeper at the high end
// and shallower at the low end.
//
// The suggested value is 1000, and I experimentally derived it
// based on perceived sameness of the brightness changes
// between 10%-20% and between 80-90%.
// I asked, "What percentage brighter does 90% look vs. 80%?"
// When I had that value, I asked, "What percentage brigher is 20% vs. 10%?"
// If the lower range changed more, I multiplied the `base` parameter by 10.
// Otherwise, I divided it by 10.
//
// # The `gamma` parameter
//
// The problem with only having a `base` parameter
// is that the minimum brightness is still quite high.
// That could be blinding in low light.
// To allow finer adjustments near the low end of the curve,
// we want the exponent to change less for smaller levels than for large levels,
// while still restricting the exponent to values between 0 and 1.
// Recall the previous approximation of our curve:
//
//   _dutyCycle(level) ~= maxValue * (base^frac) / base
//
// Inserting a `gamma` parameter allows for smoothly regulating
// the exponent's rate of change at different levels:
//
//   _dutyCycle(level) ~= maxValue * (base^inner) / base
//   where
//   inner = frac^gamma
//
// A gamma of 1.0 yields the earlier, simpler exponential.
// Increasing the gamma to 2.0 makes the low end change much more slowly,
// so that the adjustment steps below 10% yield much smaller changes
// in perceived brightness than before.
// (The high end does change slightly more rapidly to compensate,
// but that difference is barely perceptible.
// e^x for large x dominates x^2, even though for small values x^2 dominates.)
//
// Like the value for `base`,
// I arrived at the suggested gamma of 1.7 experimentally as well.
// I logged the first few values from 0% to 10%,
// aiming for some of those `_dutyCycle` values to change by 1 or less.
// With a base of 1000 and a gamma of 1.7, _dutyCycle at 10% was 9/65535.
// (The next parameter will fix the repeat values.)
//
// # The `slopeAdjust` parameter
//
// Now that the low end of the curve moves so slowly,
// rounding causes the difference between many of those levels
// to be 0.
// Uselessly spinning the encoder is a bad experience,
// so let's make sure the `_dutyCycle` changes by at least 1 per step.
// The idea is to add a small linear slope to the low end of the curve,
// gradually reducing that slope adjustment to zero at `fadeSteps`
// so as to keep the curve smooth.
// Now we arrive at the actual equation:
//
//   expPart = maxValue * (base^inner) / base
//   linear = slopeAdjust * level
//   _dutyCycle(level) = expPart + linear*(1 - frac)
//
// Or, in full (assuming base>1):
//
//   _dutyCycle(level) = (2^res - 1)*(base^[(level/fadeSteps)^gamma] / base)
//     + (slopeAdjust*level)*(1 - level/fadeSteps)
//
// The `slopeAdjust` parameter is how much steeper you want the curve to be
// when level is close to 0.
//
// To select this value, start with 0, and see if there are any repeat values
// in the first few `_dutyCycle` values.
// If there are no repeated values, you are done.
// Otherwise, subtract 0.5 from the greatest level number
// whose `_dutyCycle` value is 0, and divide by that level number.
// Use that as the `slopeAdjust` parameter.
// If you still see repeat values, increase by 0.1 or so at a time
// until the repeats turn into increments by 1.
// For the finest low-brightness adjustments, this value should never exceed 1.
  void begin(
    int pin,
    int level = 100,
    int fadeSteps = 100,
    int incAmount = 10,
    int freq = 500,
    int res = 16,
    float base = 1000.0,
    float gamma = 1.7,
    float slopeAdjust = 0.85
  );
  void increase(int amount = 0 /* 0 -> incAmount */);
  void decrease(int amount = 0 /* 0 -> incAmount */);
  void set(int level);
  int get();
  BrightnessPair_t getCurrent();
  BrightnessPair_t getNext();
  BrightnessStatus_t getStatus();
  void setCurve(BrightnessCurve_t curve);
  BrightnessCurve_t getCurve();
  BrightnessPair_t updatePWM();

 protected:
  int _signOfDelta(int32_t a, int32_t b);
  uint32_t _dutyCycle(int level);

  int _pin;
  int _freq;
  int _incAmount;
  int32_t _current;
  int32_t _next;
  BrightnessCurve_t _curve;
  SemaphoreHandle_t _mu;
};
