# Rainbow

Uses a reed switch to home the ride and count laps. A table defines timed ride segments with speed, direction and transition settings.

[Rainbow on mini-fair](https://mini-fair.com/en/model/rainbow/)

[Building instructions](https://mini-fair.com/wp-content/uploads/2026/09/instructions_rainbow.pdf) · [Wiring diagram](https://mini-fair.com/wp-content/uploads/2026/09/wiring_rainbow.pdf)

## Build and upload

1. Copy [`rainbow.ino`](rainbow.ino) into a folder named `rainbow` and open it in the Arduino IDE.
2. In Boards Manager, install the package for the board specified in the wiring diagram. Select your board and serial port under **Tools**.
3. Click **Verify** and then **Upload**. Keep the linkage free during the first test.

## Pin assignments

These are the pin numbers used by the sketch. Use the model documentation for the power supply and complete wiring.

| Arduino pin | Connection |
| --- | --- |
| D2 | Reed switch, active LOW with internal pull-up |
| D5, D7, D8 | Motor enable, IN1 and IN2 |

## Configuration

Edit `RIDE_PROGRAM` to change the sequence. `HOMING_PWM`, `POSITION_TIMEOUT_MS` and `PAUSE_BETWEEN_RIDES_MS` control homing, the sensor timeout and the wait between rides.

## License

The original mini-fair firmware and repository documentation are covered by the [MIT License](LICENSE). See [third-party notices](THIRD_PARTY_LICENSES.md) for the Arduino platform. Downloadable model files follow the terms on their own listing.
