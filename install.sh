#!/bin/bash

# Universal installation script with Bluetooth scanning and dynamic GPIO setup
# Author: sanfisko
# Repository: https://github.com/sanfisko/sup-esurf-controller
# Version: install.sh

set -e

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
NC='\033[0m'

ESP_IDF_VERSION="v5.4.1"
ESP_DIR="$HOME/esp"
ESP_IDF_PATH="$ESP_DIR/esp-idf"
PROJECT_DIR="$(pwd)"
FLASH_SPEED="115200"
MAIN_C_FILE="$PROJECT_DIR/main/main.c"

print_header() {
    echo -e "${BLUE}╔══════════════════════════════════════════════════════════════╗${NC}"
    echo -e "${BLUE}║          SUP eSurf Controller Setup (EN)                     ║${NC}"
    echo -e "${BLUE}║       github.com/sanfisko/sup-esurf-controller               ║${NC}"
    echo -e "${BLUE}╚══════════════════════════════════════════════════════════════╝${NC}"
    echo ""
}

check_system_dependencies() {
    echo -e "${BLUE}🔍 Checking system dependencies...${NC}"
    
    local missing_deps=()
    local os_type=$(uname)
    
    if ! command -v git >/dev/null 2>&1; then missing_deps+=("git"); fi
    if ! command -v cmake >/dev/null 2>&1; then missing_deps+=("cmake"); fi
    if ! command -v python3 >/dev/null 2>&1; then missing_deps+=("python3"); fi
    if ! command -v pip3 >/dev/null 2>&1 && ! command -v pip >/dev/null 2>&1; then missing_deps+=("python3-pip"); fi
    
    if [ "$os_type" != "Darwin" ]; then
        if ! command -v make >/dev/null 2>&1; then missing_deps+=("build-essential"); fi
        if ! command -v gcc >/dev/null 2>&1; then missing_deps+=("gcc"); fi
        if ! ldconfig -p | grep -q libusb; then missing_deps+=("libusb-1.0-0-dev"); fi
    fi
    
    if [ ${#missing_deps[@]} -eq 0 ]; then
        echo -e "${GREEN}✅ All system dependencies are installed${NC}"
        return 0
    else
        echo -e "${YELLOW}⚠  Missing dependencies: ${missing_deps[*]}${NC}"
        read -p "Install missing dependencies? (Y/n): " -n 1 -r
        echo
        
        if [[ ! $REPLY =~ ^[Nn]$ ]]; then
            if install_system_dependencies "${missing_deps[@]}"; then return 0; else return 1; fi
        else
            echo -e "${CYAN}Install manually:${NC}"
            if [ "$os_type" = "Darwin" ]; then
                echo -e "${YELLOW}macOS: brew install ${missing_deps[*]}${NC}"
            else
                echo -e "${YELLOW}Ubuntu/Debian: sudo apt install ${missing_deps[*]}${NC}"
                echo -e "${YELLOW}CentOS/RHEL: sudo yum install ${missing_deps[*]}${NC}"
            fi
            return 1
        fi
    fi
}

install_system_dependencies() {
    local deps=("$@")
    local os_type=$(uname)
    
    echo -e "${BLUE}🔧 Installing system dependencies...${NC}"
    
    if [ "$os_type" = "Darwin" ]; then
        if command -v brew >/dev/null 2>&1; then
            brew install "${deps[@]}"
        else
            echo -e "${RED}❌ Homebrew not found. Install brew first${NC}"
            return 1
        fi
    else
        if command -v apt >/dev/null 2>&1; then
            sudo apt update
            local apt_deps=()
            for dep in "${deps[@]}"; do
                case "$dep" in
                    "python3-pip") apt_deps+=("python3-pip") ;;
                    "build-essential") apt_deps+=("build-essential") ;;
                    "libusb-1.0-0-dev") apt_deps+=("libusb-1.0-0-dev") ;;
                    *) apt_deps+=("$dep") ;;
                esac
            done
            sudo apt install -y "${apt_deps[@]}"
            
        elif command -v yum >/dev/null 2>&1; then
            local yum_deps=()
            for dep in "${deps[@]}"; do
                case "$dep" in
                    "python3-pip") yum_deps+=("python3-pip") ;;
                    "build-essential") yum_deps+=("gcc" "gcc-c++" "make") ;;
                    "libusb-1.0-0-dev") yum_deps+=("libusb1-devel") ;;
                    *) yum_deps+=("$dep") ;;
                esac
            done
            sudo yum install -y "${yum_deps[@]}"
            
        elif command -v dnf >/dev/null 2>&1; then
            local dnf_deps=()
            for dep in "${deps[@]}"; do
                case "$dep" in
                    "python3-pip") dnf_deps+=("python3-pip") ;;
                    "build-essential") dnf_deps+=("gcc" "gcc-c++" "make") ;;
                    "libusb-1.0-0-dev") dnf_deps+=("libusb1-devel") ;;
                    *) dnf_deps+=("$dep") ;;
                esac
            done
            sudo dnf install -y "${dnf_deps[@]}"
        else
            echo -e "${RED}❌ Unknown package manager${NC}"
            return 1
        fi
    fi
    
    echo -e "${GREEN}✅ System dependencies installed${NC}"
    return 0
}

install_bluetooth_packages() {
    local os_type=$(uname)
    
    if [ "$os_type" = "Darwin" ]; then
        if command -v brew >/dev/null 2>&1; then
            brew install blueutil
        else
            echo -e "${RED}❌ Homebrew not found${NC}"
            return 1
        fi
    else
        if command -v apt >/dev/null 2>&1; then
            sudo apt update
            sudo apt install -y bluetooth bluez bluez-tools
        elif command -v yum >/dev/null 2>&1; then
            sudo yum install -y bluez bluez-tools
        elif command -v dnf >/dev/null 2>&1; then
            sudo dnf install -y bluez bluez-tools
        else
            echo -e "${RED}❌ Unknown package manager${NC}"
            return 1
        fi
    fi
    
    return 0
}

check_bluetooth_tools() {
    echo -e "${BLUE}🔍 Checking Bluetooth tools...${NC}"
    
    local tools_available=false
    local os_type=$(uname)
    
    if [ "$os_type" = "Darwin" ] && command -v blueutil >/dev/null 2>&1; then
        tools_available=true
    fi
    if command -v bluetoothctl >/dev/null 2>&1; then
        tools_available=true
    fi
    if command -v hcitool >/dev/null 2>&1; then
        tools_available=true
    fi
    
    if [ "$tools_available" = false ]; then
        echo -e "${YELLOW}⚠  Bluetooth tools not found${NC}"
        read -p "Install Bluetooth packages? (Y/n): " -n 1 -r
        echo
        
        if [[ ! $REPLY =~ ^[Nn]$ ]]; then
            if install_bluetooth_packages; then
                return 0
            else
                return 1
            fi
        else
            return 1
        fi
    fi
    
    return 0
}

enable_bluetooth() {
    echo -e "${BLUE}📡 Checking Bluetooth status...${NC}"
    
    local os_type=$(uname)
    
    if [ "$os_type" != "Darwin" ]; then
        if command -v systemctl >/dev/null 2>&1; then
            if ! systemctl is-active --quiet bluetooth; then
                sudo systemctl start bluetooth
                sleep 2
            fi
            if ! systemctl is-enabled --quiet bluetooth; then
                sudo systemctl enable bluetooth
            fi
        fi
        
        if command -v rfkill >/dev/null 2>&1; then
            if rfkill list bluetooth | grep -q "Soft blocked: yes"; then
                sudo rfkill unblock bluetooth
                sleep 2
            fi
            if rfkill list bluetooth | grep -q "Hard blocked: yes"; then
                echo -e "${RED}❌ Bluetooth is hardware blocked${NC}"
                return 1
            fi
        fi
    fi
    
    if command -v bluetoothctl >/dev/null 2>&1; then
        (
            echo "power on"
            sleep 2
            echo "agent on"
            echo "default-agent"
            echo "discoverable on"
            echo "pairable on"
            sleep 1
            echo "quit"
        ) | bluetoothctl >/dev/null 2>&1
        
        sleep 2
        local bt_status=$(echo "show" | bluetoothctl 2>/dev/null | grep "Powered:" | awk '{print $2}')
        if [ "$bt_status" != "yes" ]; then
            return 1
        fi
    fi
    
    return 0
}

scan_bluetooth_devices() {
    echo -e "${BLUE}🔍 Scanning for Bluetooth devices...${NC}"
    echo -e "${YELLOW}Turn on your BT13 remote (long press middle button)${NC}"
    echo -e "${CYAN}Scanning will take 15 seconds...${NC}"
    echo ""
    
    local devices_file="/tmp/bt_devices.txt"
    > "$devices_file"
    
    local os_type=$(uname)
    
    if [ "$os_type" = "Darwin" ] && command -v blueutil >/dev/null 2>&1; then
        if [ "$(blueutil -p)" = "0" ]; then
            blueutil -p 1
            sleep 3
        fi
        blueutil --inquiry 15 2>/dev/null | while read -r line; do
            if [[ "$line" =~ address:\ ([0-9a-fA-F:]+),\ name:\ \"(.*)\" ]]; then
                local mac="${BASH_REMATCH[1]}"
                local name="${BASH_REMATCH[2]}"
                echo "$mac|$name" >> "$devices_file"
            fi
        done
    elif command -v bluetoothctl >/dev/null 2>&1; then
        echo "remove *" | bluetoothctl >/dev/null 2>&1
        sleep 1
        
        local bt_script="/tmp/bt_scan.sh"
        cat > "$bt_script" << 'EOF'
#!/bin/bash
{
    echo "scan on"
    sleep 15
    echo "scan off"
    sleep 1
    echo "devices"
    echo "quit"
} | bluetoothctl
EOF
        chmod +x "$bt_script"
        local bt_output="/tmp/bt_output.txt"
        "$bt_script" > "$bt_output" 2>/dev/null
        rm -f "$bt_script"
        
        if [ -f "$bt_output" ]; then
            grep "^Device" "$bt_output" | while read -r line; do
                local mac=$(echo "$line" | awk '{print $2}')
                if [[ "$mac" =~ ^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$ ]]; then
                    local name=$(echo "$line" | sed "s/^Device $mac //" | sed 's/\[[^]]*\]//g' | sed 's/^ *//' | sed 's/ *$//')
                    if [ -z "$name" ]; then name="Unknown Device"; fi
                    echo "$mac|$name" >> "$devices_file"
                fi
            done
            rm -f "$bt_output"
        fi
    elif command -v hcitool >/dev/null 2>&1; then
        timeout 15 hcitool scan 2>/dev/null | grep -E "([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}" | while read -r mac name; do
            if [ -n "$mac" ]; then echo "$mac|${name:-Unknown Device}" >> "$devices_file"; fi
        done
    else
        return 1
    fi
    
    sleep 2
    if [ ! -s "$devices_file" ]; then return 1; fi
    return 0
}

manual_mac_input() {
    echo -e "${BLUE}✏  Manual MAC address input${NC}"
    echo -e "${CYAN}Enter your BT13 remote MAC address in format XX:XX:XX:XX:XX:XX${NC}"
    echo -e "${YELLOW}Example: 11:D5:EE:54:CD:C3${NC}"
    echo ""
    
    while true; do
        read -p "MAC address: " manual_mac
        if [[ "$manual_mac" =~ ^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$ ]]; then
            echo -e "${GREEN}✅ MAC address is correct: $manual_mac${NC}"
            echo "$manual_mac" > /tmp/selected_mac.txt
            return 0
        else
            echo -e "${RED}❌ Invalid MAC address format${NC}"
        fi
    done
}

select_bluetooth_device() {
    local devices_file="/tmp/bt_devices.txt"
    echo -e "${GREEN}✅ Found Bluetooth devices:${NC}"
    echo ""
    
    local devices=()
    local i=1
    
    while IFS='|' read -r mac name; do
        if [[ "$mac" =~ ^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$ ]] && [ -n "$name" ]; then
            devices+=("$mac|$name")
            echo -e "${CYAN}$i) $name ${YELLOW}($mac)${NC}"
            ((i++))
        fi
    done < "$devices_file"
    
    echo ""
    echo -e "${CYAN}$((${#devices[@]}+1))) Enter MAC address manually${NC}"
    echo -e "${CYAN}0) Skip and use default MAC${NC}"
    echo ""
    
    while true; do
        read -p "Select device (0-$((${#devices[@]}+1))): " choice
        
        if [[ "$choice" =~ ^[0-9]+$ ]] && [ "$choice" -ge 0 ] && [ "$choice" -le "$((${#devices[@]}+1))" ]; then
            if [ "$choice" -eq 0 ]; then
                echo -e "${YELLOW}⚠  Using default MAC${NC}"
                return 1
            elif [ "$choice" -eq "$((${#devices[@]}+1))" ]; then
                return $(manual_mac_input && echo 0 || echo 1)
            else
                local selected_device="${devices[$((choice-1))]}"
                local selected_mac=$(echo "$selected_device" | cut -d'|' -f1)
                local selected_name=$(echo "$selected_device" | cut -d'|' -f2)
                
                if [[ "$selected_mac" =~ ^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$ ]]; then
                    echo -e "${GREEN}✅ Selected: $selected_name ($selected_mac)${NC}"
                    echo "$selected_mac" > /tmp/selected_mac.txt
                    return 0
                else
                    echo -e "${RED}❌ Invalid MAC address format${NC}"
                fi
            fi
        else
            echo -e "${RED}❌ Invalid choice${NC}"
        fi
    done
}

update_mac_in_code() {
    local new_mac="$1"
    
    if [ ! -f "$MAIN_C_FILE" ]; then return 1; fi
    if ! [[ "$new_mac" =~ ^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$ ]]; then return 1; fi
    
    local mac_array=""
    IFS=':' read -ra MAC_PARTS <<< "$new_mac"
    for part in "${MAC_PARTS[@]}"; do
        if [ -z "$mac_array" ]; then mac_array="0x$part"; else mac_array="$mac_array, 0x$part"; fi
    done
    mac_array="{$mac_array}"
    
    cp "$MAIN_C_FILE" "$MAIN_C_FILE.backup"
    
    if sed -i.tmp "s/static esp_bd_addr_t bt13_addr = {[^}]*}/static esp_bd_addr_t bt13_addr = $mac_array/" "$MAIN_C_FILE"; then
        rm -f "$MAIN_C_FILE.tmp"
        echo -e "${GREEN}✅ MAC address updated in code: $mac_array${NC}"
        return 0
    else
        mv "$MAIN_C_FILE.backup" "$MAIN_C_FILE"
        return 1
    fi
}

bluetooth_setup() {
    echo -e "${BLUE}📡 Setting up Bluetooth device${NC}"
    echo ""
    
    if ! check_bluetooth_tools || ! enable_bluetooth || ! scan_bluetooth_devices; then
        echo -e "${YELLOW}⚠  Automatic scan unavailable or no results${NC}"
        read -p "Enter MAC manually? (y/N): " -n 1 -r
        echo
        
        if [[ $REPLY =~ ^[Yy]$ ]]; then
            if manual_mac_input; then
                local selected_mac=$(cat /tmp/selected_mac.txt)
                if update_mac_in_code "$selected_mac"; then return 0; fi
            fi
        fi
        return 1
    fi
    
    if select_bluetooth_device; then
        local selected_mac=$(cat /tmp/selected_mac.txt)
        if update_mac_in_code "$selected_mac"; then return 0; fi
    fi
    
    return 1
}

pin_setup() {
    echo -e "${BLUE}🔌 Hardware Pins Setup (GPIO)${NC}"
    echo -e "${CYAN}Default pins: PWM (Speed) = 25, Direction = 26${NC}"
    echo -e "${YELLOW}📌 Note: Temperature sensor (DS18B20) uses GPIO 4${NC}"
    echo -e "${YELLOW}📌 Note: Touch button (Deep Sleep) uses GPIO 27${NC}"
    read -p "Use default pins? (Y/n): " -n 1 -r
    echo
    
    if [[ $REPLY =~ ^[Nn]$ ]]; then
        local available_pins=(13 14 16 17 18 19 21 22 23 25 26 32 33)
        local speed_pin=""
        local dir_pin=""
        
        while true; do
            echo -e "${CYAN}Available pins for Speed (PWM): ${available_pins[*]}${NC}"
            read -p "Enter PWM/Speed pin number: " speed_pin
            if [[ " ${available_pins[*]} " =~ " ${speed_pin} " ]]; then
                break
            else
                echo -e "${RED}❌ Invalid pin. Please choose from the list.${NC}"
            fi
        done
        
        local remaining_pins=()
        for p in "${available_pins[@]}"; do
            if [[ "$p" != "$speed_pin" ]]; then
                remaining_pins+=("$p")
            fi
        done
        
        while true; do
            echo -e "${CYAN}Available pins for Direction: ${remaining_pins[*]}${NC}"
            read -p "Enter Direction pin number: " dir_pin
            if [[ " ${remaining_pins[*]} " =~ " ${dir_pin} " ]]; then
                break
            else
                echo -e "${RED}❌ Invalid pin. Please choose from the remaining list.${NC}"
            fi
        done
        
        echo -e "${BLUE}🔧 Updating pins in code...${NC}"
        cp "$MAIN_C_FILE" "$MAIN_C_FILE.backup"
        
        sed -i.tmp "s/#define MOTOR_SPEED_PIN.*/#define MOTOR_SPEED_PIN     GPIO_NUM_$speed_pin/" "$MAIN_C_FILE"
        sed -i.tmp "s/#define MOTOR_DIR_PIN.*/#define MOTOR_DIR_PIN       GPIO_NUM_$dir_pin/" "$MAIN_C_FILE"
        rm -f "$MAIN_C_FILE.tmp"
        
        echo -e "${GREEN}✅ Pins successfully updated! (PWM: $speed_pin, Direction: $dir_pin)${NC}"
    fi
}

check_esp_idf() {
    if [ -d "$ESP_IDF_PATH" ]; then
        cd "$ESP_IDF_PATH"
        local current_version=$(git describe --tags --exact-match 2>/dev/null || git rev-parse --short HEAD)
        git fetch --tags >/dev/null 2>&1
        if ! git describe --tags --exact-match >/dev/null 2>&1 || [ "$(git describe --tags --exact-match)" != "$ESP_IDF_VERSION" ]; then
            return 1
        else
            return 0
        fi
    else
        return 1
    fi
}

install_esp_idf() {
    echo -e "${BLUE}📦 Installing ESP-IDF $ESP_IDF_VERSION...${NC}"
    mkdir -p "$ESP_DIR"
    cd "$ESP_DIR"
    if [ -d "esp-idf" ]; then rm -rf esp-idf; fi
    git clone --recursive --branch $ESP_IDF_VERSION https://github.com/espressif/esp-idf.git
    cd esp-idf
    ./install.sh esp32
    echo -e "${GREEN}✅ ESP-IDF installed!${NC}"
}

update_esp_idf() {
    echo -e "${BLUE}🔄 Updating ESP-IDF...${NC}"
    cd "$ESP_IDF_PATH"
    git fetch --tags
    git checkout $ESP_IDF_VERSION
    git submodule update --init --recursive
    ./install.sh esp32
    echo -e "${GREEN}✅ ESP-IDF updated!${NC}"
}

build_project() {
    echo -e "${BLUE}🔨 Building project...${NC}"
    cd "$PROJECT_DIR"
    if [ -d "build" ]; then rm -rf build; fi
    idf.py set-target esp32
    idf.py build
}

flash_and_monitor() {
    echo -e "${BLUE}⚡ Looking for ESP32...${NC}"
    local ports=()
    for port in /dev/ttyUSB* /dev/ttyACM* /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART*; do
        if [ -e "$port" ]; then ports+=("$port"); fi
    done
    
    if [ ${#ports[@]} -eq 0 ]; then
        echo -e "${RED}❌ ESP32 not found${NC}"
        return 1
    fi
    
    local selected_port
    if [ ${#ports[@]} -eq 1 ]; then
        selected_port="${ports[0]}"
    else
        for i in "${!ports[@]}"; do echo -e "${CYAN}$((i+1))) ${ports[i]}${NC}"; done
        read -p "Select port (1-${#ports[@]}): " choice
        selected_port="${ports[$((choice-1))]}"
    fi
    
    cd "$PROJECT_DIR"
    idf.py -p "$selected_port" -b "$FLASH_SPEED" flash monitor | tee /tmp/esp32_monitor.log
    
    if [ $? -eq 0 ]; then return 0; else return 1; fi
}

analyze_monitor_logs() {
    echo -e "${BLUE}📊 Analyzing logs...${NC}"
    if grep -q "BT13\|bluetooth\|connected\|ready\|Found device\|HID" /tmp/esp32_monitor.log 2>/dev/null; then
        return 0
    else
        return 1
    fi
}

offer_cleanup() {
    echo ""
    echo -e "${YELLOW}🧹 Would you like to remove ESP-IDF to save space?${NC}"
    read -p "Remove ESP-IDF? (y/N): " -n 1 -r
    echo
    if [[ $REPLY =~ ^[Yy]$ ]]; then
        rm -rf "$ESP_DIR"
        echo -e "${GREEN}✅ ESP-IDF removed${NC}"
    fi
}

main() {
    print_header
    
    if ! check_system_dependencies; then exit 1; fi
    
    echo ""
    if check_esp_idf; then
        echo -e "${GREEN}✅ ESP-IDF is up to date${NC}"
    else
        echo -e "${YELLOW}🔄 ESP-IDF installation/update required${NC}"
        read -p "Continue? (Y/n): " -n 1 -r
        echo
        if [[ ! $REPLY =~ ^[Nn]$ ]]; then
            if [ -d "$ESP_IDF_PATH" ]; then update_esp_idf; else install_esp_idf; fi
        else
            exit 0
        fi
    fi
    
    echo ""
    bluetooth_setup || true
    
    echo ""
    pin_setup
    
    echo ""
    echo -e "${BLUE}🔧 Activating ESP-IDF...${NC}"
    cd "$PROJECT_DIR"
    source "$ESP_IDF_PATH/export.sh"
    
    echo ""
    build_project
    
    echo ""
    if flash_and_monitor; then
        if analyze_monitor_logs; then
            echo -e "${GREEN}🎉 Installation completed successfully!${NC}"
            offer_cleanup
        fi
    else
        echo -e "${RED}❌ Flashing error${NC}"
        exit 1
    fi
}

main "$@"
