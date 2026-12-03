# XIAO Sense e-paper test

This nRF Connect SDK v3.4.2 application draws one black band and one red band on a white background on the WeAct 2.13-inch GDEY0213Z98 (SSD1680, 122 × 250). It refreshes once at boot, waits for the panel to finish, then puts the panel to sleep. The panel retains the pattern when power is removed.

## Wiring

Disconnect power before wiring the display. The labels below are printed on the WeAct module and the Seeed XIAO nRF52840 Sense header.

| Display | XIAO | Signal |
| --- | --- | --- |
| VCC | 3V3 | Regulated power |
| GND | GND | Common ground |
| SCL / CLK | D8 | SPI clock |
| SDA / DIN | D10 | SPI MOSI |
| CS | D0 | Chip select |
| DC | D1 | Command or data |
| RES / RST | D2 | Display reset |
| BUSY | D3 | High during refresh |

Leave D9 (MISO) open. The display uses SPI mode 0 at 2 MHz. The application uses the panel initialization and two-color update sequence from the STM32 namur-water-counter project.

## Build and run

Open this folder in VS Code with the nRF Connect extension. Select SDK v3.4.2 and its matching toolchain. From that SDK terminal run:

```sh
west build --sysbuild -b xiao_ble/nrf52840/sense -d build .
```

On the XIAO Sense with the factory S140 v7 UF2 layout, double-tap reset. Copy `build/epaper_test/zephyr/zephyr.uf2` to the mounted drive. This replaces the running application. The image starts at 0x27000, and the application partition ends before the Zigbee project's reserved storage at 0xE2000.

Allow about 15 seconds for a full refresh. Look for two separate solid bands with white space between them. Press reset once to repeat. A steady red user LED indicates a test error. If it lights, check 3V3, ground, and the six signal connections, especially BUSY. A new pattern on the glass verifies both ink planes.
