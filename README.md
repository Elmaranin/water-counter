# XIAO Sense water meter prototype

This XIAO nRF52840 Sense firmware reports each complete hot or cold meter cycle over Zigbee after calibration. Each cycle represents 10 L by default. On a USB debug boot, the serial console automatically shows each contact change and the estimated session litres. Its e-paper display shows lifetime readings, current or completed session volumes, local date and time, and battery status.

- [Set up Zigbee2MQTT and Home Assistant](docs/zigbee2mqtt.md)
- [Display wiring and water meter connections](docs/wiring.md)
- [Build, flash, and check the display](docs/development.md)
- [Water meter design](docs/zigbee-water-meter.md)
