/*
 * gpio_app.c
 *
 * ioctl-based app for:
 *   /dev/led_dev
 *   /dev/button_dev
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>

#include "gpio_ioctl.h"

#define LED_DEV    "/dev/led_dev"
#define BUTTON_DEV "/dev/button_dev"

static void print_permission_hint(const char *path)
{
	if (errno == EACCES) {
		fprintf(stderr,
			"%s: Permission denied\n"
			"Hint: run with sudo.\n",
			path);
	} else {
		perror(path);
	}
}

static int open_led_dev(void)
{
	int fd = open(LED_DEV, O_RDWR);
	if (fd < 0)
		print_permission_hint(LED_DEV);
	return fd;
}

static int open_button_dev(void)
{
	int fd = open(BUTTON_DEV, O_RDWR);
	if (fd < 0)
		print_permission_hint(BUTTON_DEV);
	return fd;
}

static void show_led_status(void)
{
	int fd;
	struct gpio_led_status st;

	fd = open_led_dev();
	if (fd < 0)
		return;

	if (ioctl(fd, LED_IOCTL_GET_ALL, &st) < 0) {
		perror("ioctl LED_IOCTL_GET_ALL");
		close(fd);
		return;
	}

	printf("LED STATUS\n");
	printf("  LED0 : %s\n", st.led0 ? "ON" : "OFF");
	printf("  LED1 : %s\n", st.led1 ? "ON" : "OFF");

	close(fd);
}

static void show_button_status(void)
{
	int fd;
	struct gpio_button_status st;

	fd = open_button_dev();
	if (fd < 0)
		return;

	if (ioctl(fd, BTN_IOCTL_GET_ALL, &st) < 0) {
		perror("ioctl BTN_IOCTL_GET_ALL");
		close(fd);
		return;
	}

	printf("BUTTON STATUS\n");
	printf("  BTN0   : %s\n", st.btn0 ? "PRESSED" : "RELEASED");
	printf("  BTN1   : %s\n", st.btn1 ? "PRESSED" : "RELEASED");
	printf("  COUNT0 : %u\n", st.count0);
	printf("  COUNT1 : %u\n", st.count1);

	close(fd);
}

static void show_all_status(void)
{
	printf("\n================ CURRENT STATUS ================\n");
	show_led_status();
	show_button_status();
	printf("================================================\n\n");
}

static void led_ioctl_cmd(int led_id, unsigned long cmd, const char *name)
{
	int fd;
	struct gpio_led_ioctl_data data;

	if (led_id < 0 || led_id > 1) {
		printf("Invalid LED id. Use 0 or 1.\n");
		return;
	}

	fd = open_led_dev();
	if (fd < 0)
		return;

	memset(&data, 0, sizeof(data));
	data.id = led_id;

	if (ioctl(fd, cmd, &data) < 0) {
		perror("ioctl led command");
		close(fd);
		return;
	}

	printf("%s LED%d done.\n", name, led_id);
	close(fd);

	show_led_status();
}

static void clear_button_counters(void)
{
	int fd;

	fd = open_button_dev();
	if (fd < 0)
		return;

	if (ioctl(fd, BTN_IOCTL_CLEAR_COUNT) < 0) {
		perror("ioctl BTN_IOCTL_CLEAR_COUNT");
		close(fd);
		return;
	}

	printf("Button counters cleared.\n");
	close(fd);

	show_button_status();
}

static void monitor_status(int seconds)
{
	int i;

	if (seconds <= 0) {
		printf("Invalid seconds.\n");
		return;
	}

	printf("\nMonitoring for %d second(s)... Press Ctrl+C to stop.\n\n", seconds);

	for (i = 0; i < seconds; i++) {
		show_all_status();
		sleep(1);
	}
}

static void print_menu(void)
{
	printf("=============== GPIO APP ===============\n");
	printf("1.  Show all status\n");
	printf("2.  LED0 ON\n");
	printf("3.  LED0 OFF\n");
	printf("4.  LED0 TOGGLE\n");
	printf("5.  LED1 ON\n");
	printf("6.  LED1 OFF\n");
	printf("7.  LED1 TOGGLE\n");
	printf("8.  Clear button counters\n");
	printf("9.  Monitor status (10 seconds)\n");
	printf("10. Monitor status (custom seconds)\n");
	printf("0.  Exit\n");
	printf("========================================\n");
	printf("Choose: ");
}

static void clear_input_line(void)
{
	int c;
	while ((c = getchar()) != '\n' && c != EOF) { }
}

int main(void)
{
	int choice;
	int secs;

	printf("GPIO ioctl app started.\n");
	printf("Using devices:\n");
	printf("  %s\n", LED_DEV);
	printf("  %s\n\n", BUTTON_DEV);

	while (1) {
		print_menu();

		if (scanf("%d", &choice) != 1) {
			printf("Invalid input.\n");
			clear_input_line();
			continue;
		}

		switch (choice) {
		case 1:
			show_all_status();
			break;
		case 2:
			led_ioctl_cmd(0, LED_IOCTL_ON, "ON");
			break;
		case 3:
			led_ioctl_cmd(0, LED_IOCTL_OFF, "OFF");
			break;
		case 4:
			led_ioctl_cmd(0, LED_IOCTL_TOGGLE, "TOGGLE");
			break;
		case 5:
			led_ioctl_cmd(1, LED_IOCTL_ON, "ON");
			break;
		case 6:
			led_ioctl_cmd(1, LED_IOCTL_OFF, "OFF");
			break;
		case 7:
			led_ioctl_cmd(1, LED_IOCTL_TOGGLE, "TOGGLE");
			break;
		case 8:
			clear_button_counters();
			break;
		case 9:
			monitor_status(10);
			break;
		case 10:
			printf("Enter seconds: ");
			if (scanf("%d", &secs) != 1) {
				printf("Invalid input.\n");
				clear_input_line();
				break;
			}
			monitor_status(secs);
			break;
		case 0:
			printf("Exit.\n");
			return 0;
		default:
			printf("Unknown choice.\n");
			break;
		}
	}

	return 0;
}
