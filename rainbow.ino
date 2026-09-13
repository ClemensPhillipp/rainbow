/*
  Rainbow amusement ride for Arduino Uno

  Connections:
  - Reed switch: Pin 2 to GND (internal pull-up is enabled)
  - L298N ENA:   Pin 5 (PWM, remove the ENA jumper from the module)
  - L298N IN1:   Pin 7
  - L298N IN2:   Pin 8

  Ride program:
  - slow presentation lap
  - gradual acceleration
  - alternating fast and calm laps
  - short pause at the bottom position
  - direction change
  - complete slow final lap
  - immediate active braking at the bottom position
*/

// --------------------------- Pin assignment ------------------------
const byte REED_PIN = 2;
const byte MOTOR_ENA_PIN = 5;
const byte MOTOR_IN1_PIN = 7;
const byte MOTOR_IN2_PIN = 8;

// If the initial direction is wrong, swap true and false.
const bool FIRST_DIRECTION_FORWARD = true;

// ------------------------ Adjustable values ------------------------
// PWM values: 0 = off, 255 = full power.
const byte HOMING_PWM = 85;
const byte FINAL_LAP_PWM = 72;

// If the motor stalls during the final lap, increase FINAL_LAP_PWM
// gradually, for example to 78 or 82.
const unsigned long START_DELAY_MS = 3000UL;
const unsigned long PAUSE_BETWEEN_RIDES_MS = 15000UL;

// Longer active braking reduces overrun at the reed switch.
const unsigned long BRAKE_MS = 500UL;

// Speed changes smoothly between program segments.
const unsigned long SPEED_RAMP_MS = 900UL;

// The motor must come to a complete stop before changing direction.
const unsigned long MIN_DIRECTION_CHANGE_PAUSE_MS = 1000UL;

// Safety shutdown if the reed switch is not detected.
const unsigned long POSITION_TIMEOUT_MS = 45000UL;

// Normal lap detection is debounced. During the final lap, the first
// LOW edge is used to stop earlier.
const unsigned long REED_DEBOUNCE_MS = 12UL;

// Set to false when diagnostic output is no longer required.
// Output is shown in the Serial Monitor at 9600 baud.
const bool REED_LOGGING = true;

struct RideSegment {
  byte pwm;
  byte revolutions;
  bool forward;
  unsigned int pauseAfterMs;
};

/*
  Each line: {speed, laps, direction, pause afterward}
  The second half runs in reverse after a safe stop.
*/
const RideSegment RIDE_PROGRAM[] = {
  {105, 1,  FIRST_DIRECTION_FORWARD, 0},     // calm presentation lap
  {145, 1,  FIRST_DIRECTION_FORWARD, 0},     // build up the ride
  {210, 2,  FIRST_DIRECTION_FORWARD, 0},     // first fast section
  {150, 1,  FIRST_DIRECTION_FORWARD, 400},   // floating lap and short beat
  {230, 1,  FIRST_DIRECTION_FORWARD, 0},     // brief climax
  {115, 1,  FIRST_DIRECTION_FORWARD, 1000},  // slow down for direction change

  {140, 1, !FIRST_DIRECTION_FORWARD, 0},     // restart in reverse
  {215, 2, !FIRST_DIRECTION_FORWARD, 0},     // fast reverse section
  {160, 1, !FIRST_DIRECTION_FORWARD, 400},   // short recovery
  {230, 1, !FIRST_DIRECTION_FORWARD, 0},     // second climax
  {115, 1, !FIRST_DIRECTION_FORWARD, 0},     // significant slowdown
  {FINAL_LAP_PWM, 1, !FIRST_DIRECTION_FORWARD, 0} // slow final lap
};

const byte RIDE_SEGMENT_COUNT =
    sizeof(RIDE_PROGRAM) / sizeof(RIDE_PROGRAM[0]);

enum RideState {
  HOMING,
  WAITING_TO_START,
  RUNNING_PROGRAM,
  BRAKING,
  BETWEEN_SEGMENTS,
  PAUSING,
  FAULT
};

RideState state;
RideState stateAfterBraking;
unsigned long stateStartedAt = 0;

byte segmentIndex = 0;
byte revolutionsInSegment = 0;
byte pendingSegmentIndex = 0;
unsigned long pendingPauseMs = 0;
unsigned long segmentStartedAt = 0;
unsigned long lastPositionSeenAt = 0;

byte currentMotorPwm = 0;
byte segmentStartPwm = 0;

bool reedRawState = HIGH;
bool reedStableState = HIGH;
bool reedRawBecameActive = false;
bool reedBecameActive = false;
unsigned long reedRawChangedAt = 0;

void setMotorSpeed(byte pwmValue, bool forward) {
  if (pwmValue == 0) {
    analogWrite(MOTOR_ENA_PIN, 0);
    digitalWrite(MOTOR_IN1_PIN, LOW);
    digitalWrite(MOTOR_IN2_PIN, LOW);
    currentMotorPwm = 0;
    return;
  }

  digitalWrite(MOTOR_IN1_PIN, forward ? HIGH : LOW);
  digitalWrite(MOTOR_IN2_PIN, forward ? LOW : HIGH);
  analogWrite(MOTOR_ENA_PIN, pwmValue);
  currentMotorPwm = pwmValue;
}

void brakeMotor() {
  // Active braking on the L298N: both motor outputs are set equally.
  digitalWrite(MOTOR_IN1_PIN, HIGH);
  digitalWrite(MOTOR_IN2_PIN, HIGH);
  analogWrite(MOTOR_ENA_PIN, 255);
  currentMotorPwm = 0;
}

void motorOff() {
  analogWrite(MOTOR_ENA_PIN, 0);
  digitalWrite(MOTOR_IN1_PIN, LOW);
  digitalWrite(MOTOR_IN2_PIN, LOW);
  currentMotorPwm = 0;
}

void changeState(RideState newState) {
  state = newState;
  stateStartedAt = millis();
}

const __FlashStringHelper *rideStateName(RideState value) {
  switch (value) {
    case HOMING:
      return F("HOMING");
    case WAITING_TO_START:
      return F("WAITING_TO_START");
    case RUNNING_PROGRAM:
      return F("RUNNING_PROGRAM");
    case BRAKING:
      return F("BRAKING");
    case BETWEEN_SEGMENTS:
      return F("BETWEEN_SEGMENTS");
    case PAUSING:
      return F("PAUSING");
    case FAULT:
      return F("FAULT");
  }

  return F("UNKNOWN");
}

void logReedInteraction(const __FlashStringHelper *signalType,
                        bool pinState) {
  if (!REED_LOGGING) {
    return;
  }

  Serial.print(F("[REED "));
  Serial.print(millis());
  Serial.print(F(" ms] "));
  Serial.print(signalType);
  Serial.print(F(" = "));

  if (pinState == LOW) {
    Serial.print(F("ACTIVE (LOW)"));
  } else {
    Serial.print(F("OPEN (HIGH)"));
  }

  Serial.print(F(" | State="));
  Serial.print(rideStateName(state));

  if (state == RUNNING_PROGRAM) {
    Serial.print(F(" | Segment="));
    Serial.print(segmentIndex + 1);
    Serial.print(F("/"));
    Serial.print(RIDE_SEGMENT_COUNT);
  }

  Serial.println();
}

void beginBraking(RideState nextState) {
  stateAfterBraking = nextState;
  brakeMotor();
  changeState(BRAKING);
}

void enterFault(const __FlashStringHelper *message) {
  motorOff();
  changeState(FAULT);
  Serial.println(message);
  Serial.println(F("Motor switched off. Check the system and restart the Arduino."));
}

void updateReedContact() {
  const unsigned long now = millis();
  const bool currentState = digitalRead(REED_PIN);

  reedRawBecameActive = false;
  reedBecameActive = false;

  if (currentState != reedRawState) {
    reedRawState = currentState;
    reedRawChangedAt = now;
    logReedInteraction(F("RAW"), reedRawState);

    // Fast edge used only for the precise final stop.
    if (reedRawState == LOW) {
      reedRawBecameActive = true;
    }
  }

  if (reedStableState != reedRawState &&
      now - reedRawChangedAt >= REED_DEBOUNCE_MS) {
    reedStableState = reedRawState;
    logReedInteraction(F("DEBOUNCED"), reedStableState);

    // With INPUT_PULLUP, a closed reed switch reads LOW.
    if (reedStableState == LOW) {
      reedBecameActive = true;
    }
  }
}

byte rampPwm(byte fromPwm, byte toPwm,
             unsigned long elapsed, unsigned long duration) {
  if (elapsed >= duration) {
    return toPwm;
  }

  const long difference = (long)toPwm - (long)fromPwm;
  return (byte)((long)fromPwm +
                (difference * (long)elapsed) / (long)duration);
}

void startSegment(byte newSegmentIndex) {
  segmentIndex = newSegmentIndex;
  revolutionsInSegment = 0;
  segmentStartPwm = currentMotorPwm;
  segmentStartedAt = millis();
  lastPositionSeenAt = millis();

  Serial.print(F("Program segment "));
  Serial.print(segmentIndex + 1);
  Serial.print(F("/"));
  Serial.print(RIDE_SEGMENT_COUNT);
  Serial.print(F(" - PWM "));
  Serial.println(RIDE_PROGRAM[segmentIndex].pwm);
}

void startRideProgram() {
  Serial.println(F("Ride starting."));
  currentMotorPwm = 0;
  startSegment(0);
  changeState(RUNNING_PROGRAM);
}

void finishCurrentSegment() {
  const RideSegment &currentSegment = RIDE_PROGRAM[segmentIndex];

  if (segmentIndex + 1 >= RIDE_SEGMENT_COUNT) {
    Serial.println(F("Stop position reached - ride finished."));
    beginBraking(PAUSING);
    return;
  }

  pendingSegmentIndex = segmentIndex + 1;
  const RideSegment &nextSegment = RIDE_PROGRAM[pendingSegmentIndex];
  const bool directionChanges = currentSegment.forward != nextSegment.forward;

  pendingPauseMs = currentSegment.pauseAfterMs;
  if (directionChanges && pendingPauseMs < MIN_DIRECTION_CHANGE_PAUSE_MS) {
    pendingPauseMs = MIN_DIRECTION_CHANGE_PAUSE_MS;
  }

  if (pendingPauseMs > 0 || directionChanges) {
    if (directionChanges) {
      Serial.println(F("Stopped at the bottom - changing direction next."));
    } else {
      Serial.println(F("Short pause at the bottom."));
    }
    beginBraking(BETWEEN_SEGMENTS);
  } else {
    startSegment(pendingSegmentIndex);
  }
}

void setup() {
  pinMode(REED_PIN, INPUT_PULLUP);
  pinMode(MOTOR_ENA_PIN, OUTPUT);
  pinMode(MOTOR_IN1_PIN, OUTPUT);
  pinMode(MOTOR_IN2_PIN, OUTPUT);

  motorOff();
  Serial.begin(9600);

  reedRawState = digitalRead(REED_PIN);
  reedStableState = reedRawState;
  reedRawChangedAt = millis();

  if (reedStableState == LOW) {
    Serial.println(F("Start position detected."));
    changeState(WAITING_TO_START);
  } else {
    Serial.println(F("Searching for start position ..."));
    changeState(HOMING);
  }

  logReedInteraction(F("INITIAL_STATE"), reedStableState);
}

void loop() {
  const unsigned long now = millis();
  updateReedContact();

  switch (state) {
    case HOMING:
      setMotorSpeed(HOMING_PWM, FIRST_DIRECTION_FORWARD);

      if (reedRawBecameActive || reedStableState == LOW) {
        Serial.println(F("Start position found."));
        beginBraking(WAITING_TO_START);
      } else if (now - stateStartedAt >= POSITION_TIMEOUT_MS) {
        enterFault(F("ERROR: Reed switch not found during homing."));
      }
      break;

    case WAITING_TO_START:
      motorOff();
      if (now - stateStartedAt >= START_DELAY_MS) {
        startRideProgram();
      }
      break;

    case RUNNING_PROGRAM: {
      const RideSegment &segment = RIDE_PROGRAM[segmentIndex];
      const unsigned long elapsed = now - segmentStartedAt;
      const byte commandedPwm =
          rampPwm(segmentStartPwm, segment.pwm, elapsed, SPEED_RAMP_MS);
      setMotorSpeed(commandedPwm, segment.forward);

      const bool isFinalSegment = segmentIndex == RIDE_SEGMENT_COUNT - 1;

      // The final lap brakes on the first contact edge without waiting
      // for debounce. This makes the model stop earlier.
      if ((isFinalSegment && reedRawBecameActive) ||
          (!isFinalSegment && reedBecameActive)) {
        lastPositionSeenAt = now;
        revolutionsInSegment++;

        if (isFinalSegment) {
          Serial.println(F("[REED] RAW edge accepted as final stop."));
        } else {
          Serial.println(F("[REED] Debounced signal counted as a lap."));
        }

        Serial.print(F("Lap in program segment: "));
        Serial.println(revolutionsInSegment);

        if (revolutionsInSegment >= segment.revolutions) {
          finishCurrentSegment();
        }
      } else if (now - lastPositionSeenAt >= POSITION_TIMEOUT_MS) {
        enterFault(F("ERROR: Reed switch not found during the ride."));
      }
      break;
    }

    case BRAKING:
      brakeMotor();
      if (now - stateStartedAt >= BRAKE_MS) {
        motorOff();
        changeState(stateAfterBraking);
      }
      break;

    case BETWEEN_SEGMENTS:
      motorOff();
      if (now - stateStartedAt >= pendingPauseMs) {
        startSegment(pendingSegmentIndex);
        changeState(RUNNING_PROGRAM);
      }
      break;

    case PAUSING:
      motorOff();
      if (now - stateStartedAt >= PAUSE_BETWEEN_RIDES_MS) {
        Serial.println(F("Preparing the next ride."));
        changeState(WAITING_TO_START);
      }
      break;

    case FAULT:
      motorOff();
      break;
  }
}
