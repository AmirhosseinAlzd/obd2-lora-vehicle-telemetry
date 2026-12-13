# OBD-II Vehicle Telemetry over LoRa

![ESP32](https://img.shields.io/badge/ESP32-Arduino-E7352C?logo=espressif&logoColor=white)
![OBD-II](https://img.shields.io/badge/OBD--II-ELM327%20Bluetooth-2c3e50)
![LoRa](https://img.shields.io/badge/LoRa-SX1278%20433MHz-1d5fe0)
![MQTT](https://img.shields.io/badge/ThingsBoard-MQTT-660066?logo=mqtt&logoColor=white)
![License](https://img.shields.io/badge/license-All%20rights%20reserved-red)

Reads live data from a car's ECU (through the OBD-II port and CAN bus) and sends it over LoRa to a gateway, which publishes it to ThingsBoard over MQTT. It was made for fleet vehicles (taxis, company cars), to watch values such as fuel use without a mobile network in the car.

Industry project, Ferdowsi University of Mashhad, 2025.

## How it works

```
Car ECU --OBD-II--> ELM327 (Bluetooth) --> ESP32 vehicle node --LoRa--> ESP32 gateway --Wi-Fi/MQTT--> ThingsBoard
```

- `vehicle-node/`: connects to the ELM327 adapter over Bluetooth Classic, polls OBD-II PIDs, and sends one full frame every 5 seconds over LoRa.
- `gateway/`: receives the frames and publishes them as telemetry to ThingsBoard over MQTT. Wi-Fi, ThingsBoard host, port and token are set from a WiFiManager portal on first boot and saved in flash. No credentials are in the code.

## Hardware

- 2 × ESP32 DevKit, 2 × Ra-02 LoRa module (SX1278, 433 MHz)
- ELM327 Bluetooth OBD-II adapter (set its MAC address in `vehicle-node.ino`)
- Libraries: `LoRa`, `WiFiManager`, `PubSubClient`

## License

**All rights reserved.** See [LICENSE](LICENSE). For permission: info@partiot.ir

Amirhossein Alizadeh · [amirhosseinalzd.github.io](https://amirhosseinalzd.github.io)
