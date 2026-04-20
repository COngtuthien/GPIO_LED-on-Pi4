#ifndef GPIO_IOCTL_H
#define GPIO_IOCTL_H

#include <linux/ioctl.h>

struct gpio_led_ioctl_data {
	int id;
	int value;
};

struct gpio_led_status {
	int led0;
	int led1;
};

struct gpio_button_status {
	int btn0;
	int btn1;
	unsigned int count0;
	unsigned int count1;
};

#define LED_IOCTL_MAGIC 'L'
#define LED_IOCTL_ON       _IOW(LED_IOCTL_MAGIC, 0, struct gpio_led_ioctl_data)
#define LED_IOCTL_OFF      _IOW(LED_IOCTL_MAGIC, 1, struct gpio_led_ioctl_data)
#define LED_IOCTL_TOGGLE   _IOW(LED_IOCTL_MAGIC, 2, struct gpio_led_ioctl_data)
#define LED_IOCTL_GET_ONE  _IOWR(LED_IOCTL_MAGIC, 3, struct gpio_led_ioctl_data)
#define LED_IOCTL_GET_ALL  _IOR(LED_IOCTL_MAGIC, 4, struct gpio_led_status)

#define BTN_IOCTL_MAGIC 'B'
#define BTN_IOCTL_GET_ALL      _IOR(BTN_IOCTL_MAGIC, 0, struct gpio_button_status)
#define BTN_IOCTL_CLEAR_COUNT  _IO(BTN_IOCTL_MAGIC, 1)

#endif
