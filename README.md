# Raspberry Pi 4 GPIO Demo — Cross-Compile, Built-in Driver & Device Tree

> A complete guide to cross-compiling a custom Linux kernel with built-in GPIO drivers (LED + Button) for Raspberry Pi 4, including Device Tree integration and user-space testing.

---

## Table of Contents

- [Project Overview](#1-project-overview)
- [Project Structure](#2-project-structure)
- [Environment Setup (Ubuntu Host)](#3-environment-setup-ubuntu-host)
- [Copy Driver Files into Kernel Tree](#4-copy-driver-files-into-kernel-tree)
- [Kconfig & Makefile for the New Driver](#5-kconfig--makefile-for-the-new-driver)
- [Device Tree Integration](#6-device-tree-integration)
- [Enable Driver as Built-in](#7-enable-driver-as-built-in)
- [Cross-Compile the Kernel](#8-cross-compile-the-kernel)
- [Prepare the Deploy Package](#9-prepare-the-deploy-package)
- [Transfer to Raspberry Pi 4](#10-transfer-to-raspberry-pi-4)
- [Install New Kernel on Pi 4](#11-install-new-kernel-on-pi-4)
- [System Processing Flows](#12-system-processing-flows)
- [Quick Testing](#13-quick-testing)
- [Device Tree Customization](#14-device-tree-customization)
- [Rebuild Decision Reference](#15-rebuild-decision-reference)
- [Test Cases & Results](#16-test-cases--results)

---

## 1. Project Overview

This project implements two Linux platform drivers as **kernel built-ins** for Raspberry Pi 4:

| Component | Role | Device Node |
|---|---|---|
| `led_drv.c` | Controls 2 LEDs via GPIO, exports API for button driver | `/dev/led_dev` |
| `button_drv.c` | Reads 2 buttons via interrupt, toggles LEDs through exported API | `/dev/button_dev` |
| `gpio_app.c` | User-space test app using ioctl | *(user-space only)* |

**Key design decisions:**
- Drivers are **built-in** (`=y`), not loadable modules — they initialize automatically at boot via `module_platform_driver`.
- All GPIO pin assignments and hardware mappings are defined in **Device Tree**, not hard-coded in C.
- A shared header `gpio_ioctl.h` unifies ioctl commands between kernel and user-space.

---

## 2. Project Structure

### 2.1 Component Overview

| File | Role | Location in Kernel Tree |
|---|---|---|
| `led_drv.c` | LED platform driver | `drivers/misc/gpio_demo/` |
| `button_drv.c` | Button platform driver | `drivers/misc/gpio_demo/` |
| `led_api.h` | Declares `led_on` / `led_off` / `led_toggle` for cross-driver calls | `drivers/misc/gpio_demo/` |
| `gpio_ioctl.h` | Shared ioctl commands & structs (kernel + user-space) | `drivers/misc/gpio_demo/` + user-space app dir |
| `gpio_app.c` | User-space ioctl test menu | Built separately with `gcc`; not in kernel tree |
| `gpio-demo.dtsi` | Device Tree nodes for LED and Button | `arch/arm64/boot/dts/broadcom/` |
| `bcm2711-rpi-4-b.dts` | Pi 4 board DTS (includes `gpio-demo.dtsi`) | `arch/arm64/boot/dts/broadcom/` |
| `.config` | Kernel config (drivers enabled as `=y`) | `~/linux/` |
| `config.txt` | Pi boot config (selects which kernel image to load) | `/boot/firmware/` on Pi |

### 2.2 Kernel Tree Directory Layout

```
~/linux/
├── drivers/
│   └── misc/
│       ├── Kconfig                  # add: source "drivers/misc/gpio_demo/Kconfig"
│       ├── Makefile                 # add: obj-y += gpio_demo/
│       └── gpio_demo/
│           ├── Kconfig
│           ├── Makefile
│           ├── led_drv.c
│           ├── button_drv.c
│           ├── led_api.h
│           └── gpio_ioctl.h
└── arch/arm64/boot/dts/broadcom/
    ├── bcm2711-rpi-4-b.dts          # include "gpio-demo.dtsi"
    └── gpio-demo.dtsi
```

---

## 3. Environment Setup (Ubuntu Host)

### 3.1 Determine the Correct Toolchain

Run these commands **on the Pi** to identify the right toolchain:

```bash
uname -m   # aarch64 → 64-bit kernel
uname -r   # e.g. 6.12.81+rpt-rpi-v8 → branch rpi-6.12.y
```

| Pi Architecture | ARCH | CROSS_COMPILE | defconfig | KERNEL |
|---|---|---|---|---|
| `aarch64` (64-bit) | `arm64` | `aarch64-linux-gnu-` | `bcm2711_defconfig` | `kernel8` |

### 3.2 Install Dependencies & Toolchain

```bash
sudo apt update
sudo apt install -y git bc bison flex libssl-dev make libc6-dev libncurses5-dev
sudo apt install -y crossbuild-essential-arm64
```

### 3.3 Clone Raspberry Pi Kernel Source

```bash
cd ~
git clone --depth=1 --branch rpi-6.12.y https://github.com/raspberrypi/linux.git
cd ~/linux

export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export KERNEL=kernel8

make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE bcm2711_defconfig
```

> **Note:** Always keep the kernel `Image`, `DTB`, and `modules` in sync — they must all come from the same source tree.

---

## 4. Copy Driver Files into Kernel Tree

```bash
cd ~/linux
mkdir -p drivers/misc/gpio_demo

cp "/path/to/led_drv.c"       drivers/misc/gpio_demo/led_drv.c
cp "/path/to/button_drv.c"    drivers/misc/gpio_demo/button_drv.c
cp "/path/to/led_api.h"       drivers/misc/gpio_demo/led_api.h
cp "/path/to/gpio_ioctl.h"    drivers/misc/gpio_demo/gpio_ioctl.h

mkdir -p ~/gpio_demo_app
cp "/path/to/gpio_app.c"      ~/gpio_demo_app/gpio_app.c
cp "/path/to/gpio_ioctl.h"    ~/gpio_demo_app/gpio_ioctl.h
```

> **Critical:** Do not forget to copy `gpio_ioctl.h` into the kernel tree — both `led_drv.c` and `button_drv.c` include it. Missing this file causes compilation failure for both drivers.

---

## 5. Kconfig & Makefile for the New Driver

### 5.1 Create `drivers/misc/gpio_demo/Kconfig`

```kconfig
menu "GPIO demo drivers"

config GPIO_DEMO_LED
  bool "GPIO demo LED driver"
  depends on GPIOLIB && OF
  help
    Built-in platform driver for 2 LEDs.
    Creates /dev/led_dev and reads GPIOs from Device Tree.

config GPIO_DEMO_BUTTON
  bool "GPIO demo Button driver"
  depends on GPIOLIB && OF && GPIO_DEMO_LED
  help
    Built-in platform driver for 2 buttons.
    Creates /dev/button_dev, uses interrupts, and toggles LEDs
    through the exported API from led_drv.

endmenu
```

### 5.2 Create `drivers/misc/gpio_demo/Makefile`

```makefile
obj-$(CONFIG_GPIO_DEMO_LED)    += led_drv.o
obj-$(CONFIG_GPIO_DEMO_BUTTON) += button_drv.o
```

### 5.3 Register in the Main Build System

```bash
# Register Kconfig
grep -q 'source "drivers/misc/gpio_demo/Kconfig"' drivers/misc/Kconfig || \
  echo 'source "drivers/misc/gpio_demo/Kconfig"' >> drivers/misc/Kconfig

# Register Makefile entry
grep -q 'obj-y += gpio_demo/' drivers/misc/Makefile || \
  echo 'obj-y += gpio_demo/' >> drivers/misc/Makefile
```

> The `GPIO_DEMO_BUTTON` Kconfig entry **depends on** `GPIO_DEMO_LED`, preventing button driver from being enabled without the LED driver — a compile-time dependency guard.

---

## 6. Device Tree Integration

### 6.1 DT Properties Reference

| Property | Meaning | Why It's Needed |
|---|---|---|
| `compatible` | Matches node to driver via `of_match_table` | Without correct compatible string, `probe()` is never called |
| `status = "okay"` | Activates the node | Node exists in DTS but won't bind a driver if disabled |
| `pinctrl-names = "default"` | Names the default pinctrl state | Kernel applies pin config when device becomes active |
| `pinctrl-0 = <&...>` | Points to the pinctrl subnode | Separates pin config from driver logic |
| `led-gpios` | GPIO list for 2 LEDs | Driver doesn't hard-code pin numbers in C |
| `button-gpios` | GPIO list for 2 buttons | Driver reads 2 inputs from DT at probe time |
| `GPIO_ACTIVE_HIGH/LOW` | Declares logical polarity of the pin | Driver works in logical values, no manual inversion needed |
| `led-targets = <0 1>` | Maps button index to LED index | Remappable without modifying C code |
| `debounce-ms = <120 120>` | Debounce time per button (ms) | Configurable without hard-coding in driver |
| `brcm,pins` | GPIO pin numbers for pinctrl subnode | Declares which physical pins are in use |
| `brcm,function` | Pin direction: input or output | LEDs need output, buttons need input |
| `brcm,pull` | Pull-up / pull-down / none | Buttons typically need pull to prevent floating input |

### 6.2 Create `arch/arm64/boot/dts/broadcom/gpio-demo.dtsi`

```dts
#include <dt-bindings/gpio/gpio.h>

&gpio {
  gpio_demo_led_pins: gpio_demo_led_pins {
    brcm,pins     = <17 27>;
    brcm,function = <1 1>;   /* output */
    brcm,pull     = <0 0>;   /* no pull */
  };

  gpio_demo_button_pins: gpio_demo_button_pins {
    brcm,pins     = <22 23>;
    brcm,function = <0 0>;   /* input */
    brcm,pull     = <2 2>;   /* pull-up */
  };
};

&{/} {
  led_node: led_node {
    compatible    = "gpio-demo,led";
    status        = "okay";
    pinctrl-names = "default";
    pinctrl-0     = <&gpio_demo_led_pins>;
    led-gpios     = <&gpio 17 GPIO_ACTIVE_HIGH>,
                    <&gpio 27 GPIO_ACTIVE_HIGH>;
  };

  button_node: button_node {
    compatible    = "gpio-demo,button";
    status        = "okay";
    pinctrl-names = "default";
    pinctrl-0     = <&gpio_demo_button_pins>;
    button-gpios  = <&gpio 22 GPIO_ACTIVE_LOW>,
                    <&gpio 23 GPIO_ACTIVE_LOW>;
    led-targets   = <0 1>;
    debounce-ms   = <120 120>;
  };
};
```

### 6.3 Include DTSI in Pi 4 Board DTS

```bash
nano arch/arm64/boot/dts/broadcom/bcm2711-rpi-4-b.dts
```

Add this line near the top with other includes:

```dts
#include "gpio-demo.dtsi"
```

---

## 7. Enable Driver as Built-in

```bash
make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE menuconfig
```

Navigate to **GPIO demo drivers** and set:
- `GPIO demo LED driver` → **Y**
- `GPIO demo Button driver` → **Y**

Optionally set a **Local version** (e.g. `-crossgpio_ioctl`) to identify your custom kernel easily.

**Verify:**

```bash
grep CONFIG_GPIO_DEMO .config
# Expected output:
# CONFIG_GPIO_DEMO_LED=y
# CONFIG_GPIO_DEMO_BUTTON=y
```

---

## 8. Cross-Compile the Kernel

```bash
make -j$(nproc) ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE Image modules dtbs
make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE kernelrelease
```

> Even though the GPIO drivers are built-in, always build `modules` as well so the full module tree stays in sync with the new kernel image.

---

## 9. Prepare the Deploy Package

```bash
export STAGE=$HOME/rpi_stage
rm -rf "$STAGE" && mkdir -p "$STAGE"

make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE \
     INSTALL_MOD_PATH="$STAGE" modules_install

export KREL=$(make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE kernelrelease)
export DEPLOY=$HOME/pi_deploy
rm -rf "$DEPLOY" && mkdir -p "$DEPLOY"

cp arch/arm64/boot/Image                                    "$DEPLOY/kernel8-gpio-demo.img"
cp arch/arm64/boot/dts/broadcom/bcm2711-rpi-4-b.dtb        "$DEPLOY/"
tar -C "$STAGE" -czf "$DEPLOY/${KREL}-modules.tar.gz"      "lib/modules/$KREL"
echo "$KREL" > "$DEPLOY/KERNEL_RELEASE.txt"

ls -lh "$DEPLOY"
```

The deploy directory should contain exactly three items: the kernel image, the DTB, and the modules tarball.

---

## 10. Transfer to Raspberry Pi 4

```bash
scp -r ~/pi_deploy/* pi44@<IP_PI>:/home/pi44/Mock_project/
```

Replace `<IP_PI>` with your Pi's current IP address. Then SSH into the Pi to proceed with installation.

---

## 11. Install New Kernel on Pi 4

### 11.1 Backup Existing Boot Files

```bash
cd ~/Mock_project
export KREL=$(cat KERNEL_RELEASE.txt)

sudo cp /boot/firmware/config.txt   /boot/firmware/config.txt.bak
sudo cp /boot/firmware/kernel8.img  /boot/firmware/kernel8.img.bak
```

### 11.2 Install Modules, Kernel Image, and DTB

```bash
sudo tar -C / -xzf ~/Mock_project/${KREL}-modules.tar.gz

sudo cp ~/Mock_project/kernel8-gpio-demo.img  /boot/firmware/
sudo cp ~/Mock_project/bcm2711-rpi-4-b.dtb    /boot/firmware/
```

### 11.3 Update `config.txt` to Boot the Custom Kernel

```bash
grep -q '^kernel=' /boot/firmware/config.txt \
  && sudo sed -i 's/^kernel=.*/kernel=kernel8-gpio-demo.img/' /boot/firmware/config.txt \
  || echo 'kernel=kernel8-gpio-demo.img' | sudo tee -a /boot/firmware/config.txt

grep -n '^kernel=' /boot/firmware/config.txt
```

> On Raspberry Pi OS Bookworm, the boot partition is at `/boot/firmware`. Since the device nodes are baked directly into the DTB, no extra overlays in `config.txt` are needed.

### 11.4 Reboot & Verify

```bash
sudo reboot
```

After reboot:

```bash
uname -r
ls -l /dev/led_dev /dev/button_dev
dmesg | grep -E "led driver loaded|button driver loaded|led_dev|button_dev|cannot get led|cannot get button"
```

If both `probe()` functions succeeded, `/dev/led_dev` and `/dev/button_dev` appear immediately — no `insmod` or `modprobe` needed for built-in drivers.

---

## 12. System Processing Flows

### 12.1 Boot Flow

```mermaid
flowchart TD
    A([Pi Firmware]) --> B["Read kernel image & DTB<br/>from /boot/firmware"]
    B --> C["Load kernel into RAM"]
    C --> D["Kernel starts up"]
    D --> E["Built-in drivers self-register<br/>via module_platform_driver"]
    E --> F["OF core matches 'compatible' strings<br/>in DTB against driver of_match_table"]
    F --> G["led_probe called"]
    F --> H["button_probe called"]
    G --> I["/dev/led_dev created"]
    H --> J["/dev/button_dev created"]
    I --> K([System ready for user-space])
    J --> K

    style A fill:#4A90D9,color:#fff
    style K fill:#27AE60,color:#fff
    style I fill:#F39C12,color:#fff
    style J fill:#F39C12,color:#fff
```

### 12.2 LED Write Path (`echo "0 1" > /dev/led_dev`)

```mermaid
flowchart LR
    A([User-space process]) -->|write syscall| B[VFS]
    B --> C[led_write]
    C --> D[copy_from_user]
    D --> E[parse_led_cmd]
    E --> F{Command type}
    F -->|on| G[led_on]
    F -->|off| H[led_off]
    F -->|toggle| I[led_toggle]
    G & H & I --> J[led_apply_locked]
    J --> K[gpiod_set_value_cansleep]
    K --> L[GPIO level changes\n+ state updated]
    L --> M([Return to user-space])

    style A fill:#4A90D9,color:#fff
    style M fill:#27AE60,color:#fff
    style K fill:#E74C3C,color:#fff
```

### 12.3 LED Read Path (`cat /dev/led_dev`)

```mermaid
flowchart LR
    A([open /dev/led_dev]) --> B[led_open\nset file->private_data]
    B --> C([read syscall])
    C --> D[led_read]
    D --> E[Lock mutex]
    E --> F[Read state 0 and state 1\nfrom software state array]
    F --> G[Format: led0=x led1=x]
    G --> H[simple_read_from_buffer]
    H --> I([Data returned to user-space])

    style A fill:#4A90D9,color:#fff
    style I fill:#27AE60,color:#fff

    note1["`Note: state[] reflects software state,
    not re-read from hardware each time`"]
    F -.-> note1
```

### 12.4 LED ioctl Path

```mermaid
flowchart LR
    A([gpio_app]) -->|ioctl fd, LED_IOCTL_GET_ALL| B[VFS]
    B --> C[led_ioctl]
    C --> D{ioctl command}
    D -->|GET_ALL| E[led_get_value 0 and 1]
    D -->|ON/OFF/TOGGLE| F[led_on / led_off / led_toggle]
    E --> G[copy_to_user]
    F --> H[led_apply_locked\ngpiod_set_value_cansleep]
    G & H --> I([Return to app])

    style A fill:#4A90D9,color:#fff
    style I fill:#27AE60,color:#fff
```

### 12.5 Button Press — Interrupt Flow

> This is the most critical flow. Button presses are handled entirely via **hardware interrupt**, not user-space signals.

```mermaid
flowchart TD
    A([Physical button press]) --> B[GPIO voltage level changes]
    B --> C[GPIO controller raises IRQ]
    C --> D[Kernel activates threaded IRQ handler\nregistered by button driver]
    D --> E[btn_irq_thread]
    E --> F{Debounce check\nusing jiffies}
    F -->|Too soon — bounce| Z([Return IRQ_HANDLED immediately])
    F -->|OK| G[btn_get reads logical\nvalue of button]
    G --> H{Logical value = 1?\nGPIO_ACTIVE_LOW = pressed}
    H -->|No — button released| Z
    H -->|Yes — button pressed| I[Lock mutex\nIncrement count index\nUnlock]
    I --> J[led_toggle target LED index]
    J --> K[LED driver locks its own mutex]
    K --> L[Compute new_val = NOT state id]
    L --> M[led_apply_locked]
    M --> N[gpiod_set_value_cansleep\nchanges GPIO output]
    N --> O[Update state id]
    O --> P[dev_info log: buttonX pressed, toggle ledY]
    P --> Q([IRQ handler returns])

    style A fill:#4A90D9,color:#fff
    style Q fill:#27AE60,color:#fff
    style Z fill:#95A5A6,color:#fff
    style C fill:#E74C3C,color:#fff
    style N fill:#E74C3C,color:#fff
```

> **Interrupt vs Signal:** An interrupt is a hardware event entering the kernel immediately via the IRQ path. A signal is a software notification sent between processes or from kernel to user-space. The button handler in this project is an **interrupt path** — it never involves user-space.

### 12.6 gpio_app User-Space Flow

```mermaid
flowchart LR
    A([main]) --> B[Print menu]
    B --> C[User selects function]
    C --> D[Open device file\n/dev/led_dev or /dev/button_dev]
    D --> E{Operation}
    E -->|LED ON/OFF/TOGGLE| F[Build gpio_led_ioctl_data\nioctl fd, LED_IOCTL_x, &data]
    E -->|Read LED status| G[ioctl GET_ALL\ncopy_to_user]
    E -->|Read button status| H[ioctl BTN_IOCTL_GET_ALL]
    E -->|Clear counters| I[ioctl BTN_IOCTL_CLEAR_COUNT]
    F & G & H & I --> J[Display result to user]
    J --> K([Return to menu])

    style A fill:#4A90D9,color:#fff
    style K fill:#27AE60,color:#fff
```

---

## 13. Quick Testing

### 13.1 Direct read/write via Shell

```bash
# Read LED state
cat /dev/led_dev

# Turn on LED0
echo "0 1" > /dev/led_dev

# Toggle LED1
echo "1 t" > /dev/led_dev

# Read button state (btn0/btn1 value + press count)
cat /dev/button_dev

# Reset button counters
echo clear > /dev/button_dev
```

### 13.2 Build & Run User-Space App

```bash
cd ~/gpio_demo_app
gcc -Wall -O2 gpio_app.c -o gpio_app
sudo ./gpio_app
```

> `gpio_app` uses the same `gpio_ioctl.h` header as the kernel drivers. If you ever change ioctl macros or structs, update the shared header on both sides.

---

## 14. Device Tree Customization

### 14.1 Change Button-to-LED Mapping

Current mapping (button0 → LED0, button1 → LED1):

```dts
led-targets = <0 1>;
```

Cross-map (button0 → LED1, button1 → LED0):

```dts
led-targets = <1 0>;
```

Both buttons control LED0:

```dts
led-targets = <0 0>;
```

Valid values are `0` or `1` only, since `LED_NUM = 2`.

### 14.2 Change GPIO Pins

Edit `gpio-demo.dtsi` directly:

```dts
led-gpios = <&gpio 5 GPIO_ACTIVE_HIGH>,
            <&gpio 6 GPIO_ACTIVE_HIGH>;

button-gpios = <&gpio 22 GPIO_ACTIVE_LOW>,
               <&gpio 23 GPIO_ACTIVE_LOW>;
```

After changing pins, verify active-high / active-low polarity matches your physical wiring.

### 14.3 Rebuild DTB Only (No Full Kernel Rebuild Needed)

```bash
cd ~/linux
export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-

make ARCH=$ARCH CROSS_COMPILE=$CROSS_COMPILE dtbs

scp arch/arm64/boot/dts/broadcom/bcm2711-rpi-4-b.dtb \
    pi44@<IP_PI>:/home/pi44/Mock_project/

ssh pi44@<IP_PI> "sudo cp ~/Mock_project/bcm2711-rpi-4-b.dtb /boot/firmware/ && sudo reboot"
```

---

## 15. Rebuild Decision Reference

| What You Changed | What to Rebuild | Deploy Steps |
|---|---|---|
| Only `led-targets`, GPIO pins, or `debounce-ms` in DTSI | `make dtbs` only | Copy DTB → reboot |
| `led_drv.c` or `button_drv.c` source | `make Image modules dtbs` | Copy modules + kernel image + DTB → reboot |
| `.config` / changed built-in `Y`/`M` | `make Image modules dtbs` | Full deploy: modules + image + DTB → reboot |
| `gpio_app.c` only | `gcc` rebuild only | No kernel changes needed |

---

## 16. Test Cases & Results

| ID | Objective | Test Action | Flow Path | Expected Result |
|---|---|---|---|---|
| TC01 | Custom kernel boots successfully | Reboot Pi, run `uname -r` | Bootloader → new kernel image | Release string shows correct local version |
| TC02 | LED driver probes successfully | `dmesg \| grep led` | `init` → `led_probe()` | Log shows "led driver loaded" and `/dev/led_dev` ready |
| TC03 | Button driver probes successfully | `dmesg \| grep button` | `init` → `button_probe()` | Log shows "button driver loaded" with mapping info |
| TC04 | Device nodes created | `ls -l /dev/led_dev /dev/button_dev` | `led_chrdev_init()`, `button_chrdev_init()` | Both nodes exist |
| TC05 | LED write path works | `echo "0 1" > /dev/led_dev && cat /dev/led_dev` | `led_write()` → `led_on()` | Output shows `led0=1`; LED0 is physically on |
| TC06 | LED toggle via write | `echo "1 t" > /dev/led_dev && cat /dev/led_dev` | `led_write()` → `led_toggle()` | LED1 changes state on each write |
| TC07 | Button status readable | `cat /dev/button_dev` | `button_read()` | Output: `btn0=... btn1=... count0=... count1=...` |
| TC08 | Button counter clear | `echo clear > /dev/button_dev && cat /dev/button_dev` | `button_write()` | `count0` and `count1` reset to `0` |
| TC09 | LED ioctl works | Run `gpio_app`, select LED ON / Show all status | `gpio_app` → `ioctl()` → `led_ioctl()` | App shows correct state; LED responds |
| TC10 | Button ioctl works | Run `gpio_app`, select show status / clear counters | `gpio_app` → `ioctl()` → `button_ioctl()` | App shows correct count; clear works |
| TC11 | Physical button toggles LED | Press button0 or button1 on circuit | IRQ → `btn_irq_thread()` → `led_toggle()` | Target LED changes state; press count increments by 1 |
| TC12 | DT mapping change works | Edit `led-targets`, rebuild DTB, copy, reboot, press buttons | Device Tree → `button_probe()` → IRQ path | Buttons now control LEDs per new mapping |
