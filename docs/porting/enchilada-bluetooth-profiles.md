# OnePlus 6 Bluetooth profile bring-up

## Confirmed before this change

- The WCN3990 on UART6 reaches HCI and can be handed to iOS via `hakios.bthci.c` and the Skywalk kernel pipe. The existing `root.apfs` contains `/lib/libhakios.bt.dylib`. The user reports that pairing and connecting have worked, but HID input and audio have not been verified as working.
- In `logs/171600-run.log.live`, the first `bluetoothd` starts before the controller is published and exits after seeing an all-zero address. A later instance opens the HCI node and scans; LE advertisements reach it. This log does not show a HID or audio profile connection.

## Kernel transport changes

- The Skywalk receive queue now records H4 packet lengths and gives iOS one complete packet per slot. Previously it could merge several packets or split one at a slot boundary. A frame larger than a slot is dropped whole and counted.
- The Skywalk slot size is 4096 bytes; its RX byte queue is 64 KiB. TX reads every buflet of a slot as one H4 packet. Kernel-control writes are queued atomically across their mbufs. The host HCI queue and WCN3990 UART receive ring are 64 KiB each. The bridge checks incoming controller traffic after every 16 transmitted packets so sustained audio traffic does not starve replies.
- Logs and `kern.hakios` sysctls count ACL, SCO, ISO and LE ATT packets, connection events, L2CAP connection requests, Skywalk drops and UART overflow. L2CAP logs label the standard HID control/interrupt, AVDTP and AVCTP PSMs. These are diagnostics, not profile implementations.

## Phone validation needed

Boot the new kernel with the already working Bluetooth parameters (`bt=4`, the known `bt_mac`, and any existing `bt_after`). Add `bt_lines=300` if more bluetoothd detail is needed. Keep the current APFS images. Pair and use one HID peripheral and one audio peripheral, then inspect the newest run log for:

- `HCI ... connection`, `authentication`, and `disconnect` status;
- `L2CAP connection request PSM 0x11/0x13` for classic Bluetooth HID, or ACL traffic and the iOS HID service for LE HID;
- `PSM 0x19` for AVDTP audio and `0x17` for AVCTP controls; SCO packet counts for call audio;
- `bt_skywalk_rx_dropped_bytes` and `bt_uart_rx_overflow_bytes` staying at zero.

Successful pairing alone does not establish HID or audio support. If iOS never opens those profile channels, the next work is in bluetoothd's profile setup or its userland integration. If it opens them but packets stall, investigate the HCI/Skywalk bridge and controller flow control. Do not claim a profile works until the device actually sends input or plays audio on the phone.

No `.apfs` image was rebuilt for these kernel changes. Any later userland rebuild needs the owner's build parameters first.
