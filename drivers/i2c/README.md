# Qualcomm GENI I2C transfer core

`hakios.geni_i2c.c` is the reusable GENI serial-engine master transport extracted from the Enchilada Synaptics touchscreen prototype.
It implements the polled FIFO/PIO protocol path and exposes register-access callbacks, timing selection, initialization, read, write,
combined write/read, and recovery functions through `sys/hakios.geni_i2c.h`.

## Deliberate boundary

This is not a complete controller/board driver. Each bus client must provide:

- mapped GENI serial-engine and QUP wrapper registers;
- valid wrapper AHB and serial-engine clocks, including the selected source rate;
- board-specific pin muxing and any required device power/reset sequencing;
- exclusive or externally serialized access to a shared `struct geni_i2c` instance.

The engine does not discover controllers, configure GPIOs, vote GCC clocks, enable regulators, or manage device-specific register maps.
The current Enchilada touchscreen client remains responsible for I2C12 hardware setup and uses this shared transfer core.

The next Enchilada client is expected to configure I2C10 (QUPv3 wrapper 1, serial engine 2) for the BQ27411 fuel gauge at 7-bit
address `0x55`, using the board's 100 kHz bus setting. That controller initialization is a separate change and is not included here.

## Hardware safety

The first clients should perform read-only identification and telemetry. This transfer core has no knowledge of the attached device
and cannot enforce device-specific safe register ranges.
