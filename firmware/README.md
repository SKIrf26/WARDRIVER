# Firmware files

The release `.bin` file is **attached to the GitHub Release**, not committed in this repository (it is large and changes every release). To make it yourself from the source, see [../docs/BUILDING.md](../docs/BUILDING.md).

## What is in a release

| File | What it is | When to use it |
|---|---|---|
| `SKIrf_WARDRIVER_C5_CYD_Beta_2.bin` | One complete image (bootloader, partition table, application) | First install, update, or a clean re-flash. Write at address `0x0`. Resets the settings saved in the board; files on the microSD card stay. |
| `SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin` | The application only | Update a board that already runs Beta 1 or Beta 2 and keep its settings (calibration, GPS pins, theme, records, logs in flash). Write at address `0x10000`. |
| `SHA256SUMS.txt` | Checksums of the files | Check your download is intact |

The image is built for 8 MB of flash, so it also runs on boards with 16 MB.

## Flash the image

1. Install Python 3, then `pip install esptool`.
2. Plug the board into the computer with a USB **data** cable, in the **left** USB-C port.
3. Find the port (Windows: `COM3` or similar in Device Manager; macOS: `/dev/cu.usbserial...`; Linux: `/dev/ttyUSB0` or `/dev/ttyACM0`).
4. Run:

   ```
   esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x0 SKIrf_WARDRIVER_C5_CYD_Beta_2.bin
   ```
5. If the board is not found or the upload cannot connect, unplug the cable, HOLD the board's BOOT button, plug the cable in, release BOOT, and run the command again (this puts the chip in download mode).
6. After it finishes the board restarts, asks for touch calibration, and the boot screen shows **BETA 2** under the logo.

To update from Beta 1 and keep your settings, use the APP-ONLY file instead:

   ```
   esptool --chip esp32c5 --port YOUR_PORT --baud 460800 write-flash 0x10000 SKIrf_WARDRIVER_C5_CYD_Beta_2_APP-ONLY_0x10000.bin
   ```

The board has more than one USB-C port. Use the **left** one (the USB-UART port): the computer can put the chip into flashing mode by itself there. The middle port is the chip's own USB port and needs the BOOT + RESET sequence by hand.

Check the download first: on Linux/macOS `shasum -a 256 -c SHA256SUMS.txt`, on Windows PowerShell `Get-FileHash .\SKIrf_WARDRIVER_C5_CYD_Beta_2.bin -Algorithm SHA256`.
