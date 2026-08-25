# SUP eSurf Controller

> 🌍 **English version** | **[Русская версия →](README_ru.md)**

Smart controller for electric SUP boards (eFoil/eSurf) based on ESP32 with Bluetooth remote, capacitive touch power management, soft start, and thermal protection.

## 🚀 Key Features

- **Smart Control**: 3 optimized gears (33%, 66%, 100%) for smooth start and cruising.
- **Smooth Acceleration**: Asynchronous soft start algorithms to protect the motor and driver from current spikes.
- **Deep Sleep**: Power the board on/off by holding a touch button through the hull (splash-proof).
- **Power Sync & Auto-Sleep**: When the remote is turned off, the ESP32 automatically enters deep sleep. The board also goes to sleep after 3 minutes of lost connection to save battery.
- **Smart Auto-Recovery**: If connection is lost (remote falls in water), the motor stops instantly, and the board enters fast-scan mode to reconnect.
- **Thermal Protection**: DS18B20 sensor on the heatsink. Limits power to gear 1 at 60°C, and forces a complete stop at 80°C.
- **Haptic Feedback**: A short smooth motor spin (1 sec) indicates successful boot or wake-up.

## 🛒 Required Components

- **Bluetooth remote BT13**: tested and working
- **Motor controller**: ONLY ZS-X11FV3 (up to 60V/300W)
- **Brushless motor**: water jet or foil motor
- **ESP32 board**: classic version (e.g., WROOM-32E)
- **Touch button**: TTP223 module (red board)
- **Temperature sensor**: DS18B20 (digital) + 4.7k Ohm resistor

## 🔌 Detailed Wiring Guide

### 1. ZS-X11FV3 Motor Controller Setup
By default, the driver expects an analog throttle. You must switch it to digital PWM mode:
1. Turn the blue potentiometer on the driver board counterclockwise to the absolute minimum.
2. Press and hold the small switch button on the board, then apply main battery power.
3. The LED will flash and go out. Release the button.
4. Short press the button until the LED flashes exactly **TWICE** (PWM mode).
5. Hold the button for 2 seconds. The LED will stay on — settings saved.

**Signal Wiring:**
* `ESP32 GPIO 25` ➔ Controller `Signal input` terminal.
* `ESP32 GND` ➔ Controller `Signal GND` terminal. Common ground is mandatory!
*(Note: Reverse is disabled in this firmware, DIR terminal is not used).*

### 2. TTP223 Touch Button Setup
The module works through up to 5mm of plastic, allowing internal waterproof mounting.
* Module `VCC` ➔ `3.3V` pin on ESP32. (NOT 5V!)
* Module `GND` ➔ `GND` pin on ESP32.
* Module `I/O` ➔ `GPIO 27` pin on ESP32.

### 3. DS18B20 Temperature Sensor Setup
Press the flat side of the black sensor housing against the aluminum heatsink of the motor controller (use thermal paste) and secure it with a zip tie. 
Looking at the flat side with pins pointing down (left to right):
1. **Left Pin (GND)** ➔ `GND` pin on ESP32.
2. **Middle Pin (DQ - Data)** ➔ `GPIO 4` pin on ESP32.
3. **Right Pin (VDD - Power)** ➔ `3.3V` pin on ESP32.
*Crucial: You must solder a 4.7k Ohm pull-up resistor between the Middle (DQ) and Right (VDD) pins.*

## ⚡ Installation

The installation script features an interactive menu. It will automatically find your remote, configure its MAC address, and set up GPIO pins.

```bash
git clone [https://github.com/sanfisko/sup-esurf-controller.git](https://github.com/sanfisko/sup-esurf-controller.git)
cd sup-esurf-controller
./install.sh
```

## 🎮 BT13 Control Logic

- **Short press (+)**: Increase speed gear (33% ➔ 66% ➔ 100%).
- **Short press (-)**: Decrease speed gear. Ignored if the motor is already stopped.
- **Long press (+)**: Smoothly accelerate to maximum speed (100%).
- **Long press (-)**: Smoothly stop the motor.
- **Middle button**: Instant motor stop (Emergency brake).
- **Long hold middle button**: Powers off the remote. The ESP32 will detect this and automatically enter deep sleep.

## 💤 Deep Sleep Operation

- To wake up the board: touch the TTP223 sensor area. After 1 second, the motor will pulse, indicating it's ready.
- To turn off the board: hold your finger on the sensor for 3 seconds. The ESP32 LED will blink 3 times and go to sleep. Short taps and water splashes are ignored.

## 📝 License
MIT License
