# Bundled libraries

`SensorLib/` is [SensorLib](https://github.com/lewisxhe/SensorsLib) 0.3.3 by Lewis He (MIT License, see
`SensorLib/LICENSE`), as shipped in Waveshare's
[ESP32-S3-Touch-AMOLED-1.8](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-1.8) examples. weather32 uses it
for the PCF85063 real-time clock.

It's trimmed to what builds here: the datasheets, examples and the Bosch BHI260AP/BMM150 drivers and firmware
(about 43 MB) are left out.
