# Edge AI BMS – ESP32-S3 deployment/test harness

## Included models
- `soc_mlp_int8.tflite` embedded in `model_data.h` (INT8 TFLite Micro).
- `linear_models.h` contains the supplied SOH (9-feature) and RUL (7-feature) coefficients.
- `edge_ai_bms.ino` loads the SoC model and provides serial inference commands.

This is a standalone model test firmware. It does not replace the existing NASA CSV logger.

## Build
Target: ESP32-S3 DevKit, Arduino framework, Serial Monitor at 115200 baud.
Install an ESP32-compatible TensorFlow Lite Micro library exposing:
- `tensorflow/lite/micro/all_ops_resolver.h`
- `tensorflow/lite/micro/micro_interpreter.h`
- `tensorflow/lite/micro/micro_error_reporter.h`
- `tensorflow/lite/schema/schema_generated.h`

The sketch uses the MicroInterpreter constructor accepting an ErrorReporter. Some
TFLM Arduino ports use a different constructor/API; adapt that one line if needed.
Tensor arena is 96 KiB; increase `TENSOR_ARENA_SIZE` if AllocateTensors fails.

## Serial commands
Set Serial Monitor line ending to **Newline**.

- `INFO` – print tensor dimensions, type and quantization.
- `HELP` – list commands.
- `SOC,<x1>,<x2>,...` – run INT8 SoC inference. Supply exactly the input element
  count printed at boot, using the exact feature order and preprocessing from training.
- `SOH,<9 values>` – feature order:
  `max_voltage_V,min_voltage_V,mean_voltage_V,mean_current_A,mean_temperature_C,max_temperature_C,discharge_time_s,age,soh_prev`
- `RUL,<7 values>` – feature order:
  `age,soh_s,slope,mean_temperature_C,mean_current_A,v_rel,min_voltage_V`

Example syntax (not validated battery predictions):
`SOH,4.15,3.45,3.85,0.4,29,32,3600,10,0.98`
`RUL,10,0.96,-0.002,29,0.4,0.83,3.45`

## Important model-integration gap
The supplied TFLite asset does not provide the training feature names/order,
input scaler parameters, or target inverse-transform in the accompanying files.
The firmware therefore accepts explicit preprocessed SoC features over Serial;
it intentionally does not guess a mapping from cell voltages/temperatures/current.
For SOH/RUL the header gives feature order and coefficients, but not input
normalization or target units/scaling. Verify these against the model training code.

For real-time integration, obtain the training/export script or a feature contract
that defines exact features, order, normalization, sampling window and target units.
Then connect those features to the calibrated sensor pipeline.

## Safe test sequence
1. Test with the battery disconnected; power ESP32-S3 from USB.
2. Confirm the model loads and record the input/output tensor information.
3. Use a known validation row transformed by the original training scaler.
4. Compare ESP32 output against the original Python/TFLite reference output.
5. Repeat across multiple rows and boundary cases before integrating live sensors.

This is an experimental inference harness, **not a safety-certified BMS**.
Keep independent hardware protection for cell over/under-voltage, overcurrent,
temperature, balancing and charge/discharge disconnect. ML predictions must
never be the only protection layer.
