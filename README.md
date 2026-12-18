# MDZ WiFi Bridge

Experimental Wi-Fi adapter firmware for an ESP32-S3 N8R8 (8 MB flash and 8 MB PSRAM). It uses Espressif ESP-IoT-Bridge for Wi-Fi STA-to-USB IPv4 NAT and DHCP, with a local USB setup page.

## Build
Open Actions → Build MDZ WiFi Bridge, run the workflow, and wait for a successful result. Download the artifact and extract the single .bin. The build uses a pinned Espressif upstream revision and ESP-IDF 5.5.1. Hardware testing is still required.

## Flash on Windows
Disconnect any other ESP32 boards. Check the serial port and back up existing flash if needed. Flashing changes the contents of the selected device.

```cmd
python -m esptool --port COM6 read-flash 0 0x800000 esp32-backup.bin
python -m esptool --chip esp32s3 --port COM6 write-flash 0x0 MDZ-WiFi-Bridge-ESP32S3-N8R8.bin
```

Use the UART port for flashing and native USB/OTG port for network data. Port numbers can differ. If the device was previously used and stale NVS causes problems, back it up and erase flash before reflashing.

## Connect the Pi
1. Disconnect the Pi's unused Ethernet cable and connect the ESP32 native USB port with a USB data cable.
2. In a Pi terminal, run `ip -br addr` and `ip route`. Find the default gateway on the new USB Ethernet interface.
3. Open that gateway's numeric IPv4 address using HTTP in the Pi browser.
4. Enter your own 2.4 GHz Wi-Fi credentials in the local form and reconnect after the bridge restarts. Do not put your credentials in GitHub.
5. Test `ping -c 4 1.1.1.1` and `ping -c 4 raspberrypi.com`.

This is a USB Ethernet/NAT adapter, not a monitor-mode Wi-Fi card. Speed is limited by ESP32-S3 full-speed USB and Wi-Fi. Keep the board connected to a stable power source. 

Upstream: [Espressif ESP-IoT-Bridge](https://github.com/espressif/esp-iot-bridge) (Apache-2.0). The custom setup app is also Apache-2.0.
