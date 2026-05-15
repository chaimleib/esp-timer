#include <Arduino.h>

typedef struct PinEvent
{
  int pin;
  unsigned long ts;
  bool state;
} PinEvent;

class PinCleaner
{
 public:
  PinCleaner() = default;
  void begin(int pin, unsigned long deadTime = 50);

  bool getLast();
  bool read();
  bool changed();
  bool rose();
  bool fell();
  void setDeadTime(unsigned long t);
  unsigned long getDeadTime();

 protected:
  bool _read();
  PinEvent _lastCommit;
  PinEvent _lastChange;
  SemaphoreHandle_t _mu;
  bool _changed;
  bool _fell;
  bool _rose;
  unsigned long _deadTime;
}; // End of class PinCleaner
