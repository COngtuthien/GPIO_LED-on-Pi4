// led_drv.c
// 2 LEDs, one device file: /dev/led_dev
// write:
//   echo "0 1" > /dev/led_dev      -> LED0 ON
//   echo "1 0" > /dev/led_dev      -> LED1 OFF
//   echo "0 t" > /dev/led_dev      -> LED0 TOGGLE
// read:
//   cat /dev/led_dev               -> led0=0 led1=1
// ioctl:
//   LED_IOCTL_ON / OFF / TOGGLE / GET_ONE / GET_ALL

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/gpio/consumer.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/version.h>
#include <linux/string.h>

#include "led_api.h"
#include "gpio_ioctl.h"

#define LED_NAME  "led_dev"
#define LED_CLASS "led_class"

struct led_dev_data {
	struct device *dev;
	struct gpio_desc *led[LED_NUM];
	int state[LED_NUM];
	struct mutex lock;

	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *cdev_dev;
};

static struct led_dev_data *g_led;

static int led_apply_locked(struct led_dev_data *d, int id, int val)
{
	if (!d)
		return -ENODEV;
	if (id < 0 || id >= LED_NUM)
		return -EINVAL;

	val = !!val;
	gpiod_set_value_cansleep(d->led[id], val);
	d->state[id] = val;
	dev_info(d->dev, "led%d -> %d\n", id, val);

	return 0;
}

static int led_get_value(int id, int *value)
{
	struct led_dev_data *d = g_led;

	if (!d)
		return -ENODEV;
	if (id < 0 || id >= LED_NUM)
		return -EINVAL;
	if (!value)
		return -EINVAL;

	mutex_lock(&d->lock);
	*value = d->state[id];
	mutex_unlock(&d->lock);

	return 0;
}

int led_on(int id)
{
	int ret;
	struct led_dev_data *d = g_led;

	if (!d)
		return -ENODEV;

	mutex_lock(&d->lock);
	ret = led_apply_locked(d, id, 1);
	mutex_unlock(&d->lock);

	return ret;
}
EXPORT_SYMBOL_GPL(led_on);

int led_off(int id)
{
	int ret;
	struct led_dev_data *d = g_led;

	if (!d)
		return -ENODEV;

	mutex_lock(&d->lock);
	ret = led_apply_locked(d, id, 0);
	mutex_unlock(&d->lock);

	return ret;
}
EXPORT_SYMBOL_GPL(led_off);

int led_toggle(int id)
{
	int ret;
	int new_val;
	struct led_dev_data *d = g_led;

	if (!d)
		return -ENODEV;
	if (id < 0 || id >= LED_NUM)
		return -EINVAL;

	mutex_lock(&d->lock);
	new_val = !d->state[id];
	ret = led_apply_locked(d, id, new_val);
	mutex_unlock(&d->lock);

	return ret;
}
EXPORT_SYMBOL_GPL(led_toggle);

static int led_open(struct inode *inode, struct file *file)
{
	struct led_dev_data *d;

	d = container_of(inode->i_cdev, struct led_dev_data, cdev);
	file->private_data = d;
	return 0;
}

static int led_release(struct inode *inode, struct file *file)
{
	return 0;
}

static ssize_t led_read(struct file *file, char __user *buf,
			size_t count, loff_t *ppos)
{
	struct led_dev_data *d = file->private_data;
	char tmp[64];
	int len;
	int s0, s1;

	mutex_lock(&d->lock);
	s0 = d->state[0];
	s1 = d->state[1];
	mutex_unlock(&d->lock);

	len = scnprintf(tmp, sizeof(tmp), "led0=%d led1=%d\n", s0, s1);
	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static int parse_led_cmd(const char *kbuf, int *id, int *cmd)
{
	char op[16];
	int n;

	n = sscanf(kbuf, "%d %15s", id, op);
	if (n != 2)
		return -EINVAL;

	if (*id < 0 || *id >= LED_NUM)
		return -EINVAL;

	if (!strcmp(op, "0") || !strcmp(op, "off"))
		*cmd = 0;
	else if (!strcmp(op, "1") || !strcmp(op, "on"))
		*cmd = 1;
	else if (!strcmp(op, "2") || !strcmp(op, "t") || !strcmp(op, "toggle"))
		*cmd = 2;
	else
		return -EINVAL;

	return 0;
}

static ssize_t led_write(struct file *file, const char __user *buf,
			 size_t count, loff_t *ppos)
{
	char kbuf[32];
	int id;
	int cmd;
	int ret;

	if (count == 0)
		return 0;
	if (count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	ret = parse_led_cmd(kbuf, &id, &cmd);
	if (ret)
		return ret;

	if (cmd == 0)
		ret = led_off(id);
	else if (cmd == 1)
		ret = led_on(id);
	else
		ret = led_toggle(id);

	if (ret)
		return ret;

	return count;
}

static long led_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct gpio_led_ioctl_data data;
	struct gpio_led_status st;
	int ret;

	switch (cmd) {
	case LED_IOCTL_ON:
		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;
		return led_on(data.id);

	case LED_IOCTL_OFF:
		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;
		return led_off(data.id);

	case LED_IOCTL_TOGGLE:
		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;
		return led_toggle(data.id);

	case LED_IOCTL_GET_ONE:
		if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
			return -EFAULT;

		ret = led_get_value(data.id, &data.value);
		if (ret)
			return ret;

		if (copy_to_user((void __user *)arg, &data, sizeof(data)))
			return -EFAULT;

		return 0;

	case LED_IOCTL_GET_ALL:
		ret = led_get_value(0, &st.led0);
		if (ret)
			return ret;

		ret = led_get_value(1, &st.led1);
		if (ret)
			return ret;

		if (copy_to_user((void __user *)arg, &st, sizeof(st)))
			return -EFAULT;

		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations led_fops = {
	.owner          = THIS_MODULE,
	.open           = led_open,
	.release        = led_release,
	.read           = led_read,
	.write          = led_write,
	.unlocked_ioctl = led_ioctl,
	.llseek         = noop_llseek,
};

static int led_chrdev_init(struct led_dev_data *d)
{
	int ret;

	ret = alloc_chrdev_region(&d->devt, 0, 1, LED_NAME);
	if (ret)
		return ret;

	cdev_init(&d->cdev, &led_fops);
	d->cdev.owner = THIS_MODULE;

	ret = cdev_add(&d->cdev, d->devt, 1);
	if (ret)
		goto err_unreg;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	d->class = class_create(LED_CLASS);
#else
	d->class = class_create(THIS_MODULE, LED_CLASS);
#endif
	if (IS_ERR(d->class)) {
		ret = PTR_ERR(d->class);
		d->class = NULL;
		goto err_cdev;
	}

	d->cdev_dev = device_create(d->class, NULL, d->devt, NULL, LED_NAME);
	if (IS_ERR(d->cdev_dev)) {
		ret = PTR_ERR(d->cdev_dev);
		d->cdev_dev = NULL;
		goto err_class;
	}

	return 0;

err_class:
	class_destroy(d->class);
	d->class = NULL;
err_cdev:
	cdev_del(&d->cdev);
err_unreg:
	unregister_chrdev_region(d->devt, 1);
	return ret;
}

static void led_chrdev_deinit(struct led_dev_data *d)
{
	if (!d)
		return;

	if (d->cdev_dev)
		device_destroy(d->class, d->devt);

	if (d->class)
		class_destroy(d->class);

	cdev_del(&d->cdev);
	unregister_chrdev_region(d->devt, 1);
}

static int led_probe(struct platform_device *pdev)
{
	struct led_dev_data *d;
	int count;
	int i;
	int ret;

	if (g_led)
		return -EBUSY;

	count = gpiod_count(&pdev->dev, "led");
	if (count < 0)
		return count;

	if (count != LED_NUM) {
		dev_err(&pdev->dev, "need %d leds in led-gpios, got %d\n",
			LED_NUM, count);
		return -EINVAL;
	}

	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	d->dev = &pdev->dev;
	mutex_init(&d->lock);

	for (i = 0; i < LED_NUM; i++) {
		d->led[i] = devm_gpiod_get_index(&pdev->dev, "led", i, GPIOD_OUT_LOW);
		if (IS_ERR(d->led[i])) {
			ret = PTR_ERR(d->led[i]);
			dev_err(&pdev->dev, "cannot get led[%d]: %d\n", i, ret);
			return ret;
		}
		d->state[i] = 0;
	}

	ret = led_chrdev_init(d);
	if (ret) {
		dev_err(&pdev->dev, "cannot create /dev/%s: %d\n", LED_NAME, ret);
		return ret;
	}

	platform_set_drvdata(pdev, d);
	g_led = d;

	dev_info(&pdev->dev, "led driver loaded\n");
	dev_info(&pdev->dev, "/dev/%s ready\n", LED_NAME);
	dev_info(&pdev->dev, "write: echo \"0 1\" > /dev/%s\n", LED_NAME);
	dev_info(&pdev->dev, "write: echo \"1 t\" > /dev/%s\n", LED_NAME);
	dev_info(&pdev->dev, "read : cat /dev/%s\n", LED_NAME);
	dev_info(&pdev->dev, "ioctl: LED_IOCTL_ON/OFF/TOGGLE/GET_ONE/GET_ALL\n");

	return 0;
}

static void led_remove(struct platform_device *pdev)
{
	struct led_dev_data *d = platform_get_drvdata(pdev);
	int i;

	if (!d)
		return;

	mutex_lock(&d->lock);
	for (i = 0; i < LED_NUM; i++)
		led_apply_locked(d, i, 0);
	mutex_unlock(&d->lock);

	g_led = NULL;
	led_chrdev_deinit(d);

	dev_info(&pdev->dev, "led driver removed\n");
}

static const struct of_device_id led_of_match[] = {
	{ .compatible = "gpio-demo,led" },
	{ }
};
MODULE_DEVICE_TABLE(of, led_of_match);

static struct platform_driver led_driver = {
	.probe  = led_probe,
	.remove = led_remove,
	.driver = {
		.name = "led_drv",
		.of_match_table = led_of_match,
	},
};

module_platform_driver(led_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("CongVT21");
MODULE_DESCRIPTION("2 LED platform driver with one device file /dev/led_dev");
