# ESP32-C3 SuperMini ESP32-C3 SuperMini — MAX9814 version

Compact Xiaozhi voice assistant for a 128x64 SSD1306 OLED, MAX9814 analog
microphone amplifier, MAX98357A I2S speaker amplifier, and one external action
button. The INMP441 digital microphone is not used in this version.

## Wiring

| Function | GPIO |
| --- | ---: |
| OLED SDA | 21 |
| OLED SCL | 20 |
| MAX98357A BCLK/SCK | 2 |
| MAX98357A LRC/WS | 1 |
| MAX98357A DIN | 3 |
| MAX9814 OUT | 4 (ADC1_CH4) |
| Action button to GND | 10 |

Power and grounding:

- MAX9814 VCC -> 3V3; MAX9814 GND -> GND.
- MAX9814 OUT -> GPIO4. Do not connect its OUT pin to an I2S pin.
- MAX98357A VIN -> 5V (or the module's supported supply); GND -> common GND.
- OLED VCC -> 3V3 and GND -> common GND.
- All modules and ESP32-C3 must share GND.
- Remove the INMP441 module and its BCLK/WS/SD connections.

The firmware samples the MAX9814 output using ADC1 continuous mode at 24 kHz.
The speaker continues to use I2S TX. GPIO10 provides push-to-talk/toggle-chat
control and Wi-Fi configuration access.

The OLED face is an original LVGL implementation inspired by the appearance and
documented behaviors of RoboEyes. No Adafruit GFX or RoboEyes source is embedded.
