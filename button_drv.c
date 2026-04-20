// button_drv.c
// 2 buttons, one device file: /dev/button_dev
// read:
//   cat /dev/button_dev
//   -> btn0=0 btn1=1 count0=3 count1=4
// write:
//   echo clear > /dev/button_dev
// ioctl:
//   BTN_IOCTL_GET_ALL / BTN_IOCTL_CLEAR_COUNT
//
// Button press toggles LED through exported APIs from led_drv.

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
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

#define BTN_NUM 2
#define BTN_NAME  "button_dev"
#define BTN_CLASS "button_class"
#define DEF_DEBOUNCE_MS 120

struct button_dev_data {
	struct device *dev;
	struct gpio_desc *btn[BTN_NUM];
	int irq[BTN_NUM];
	u32 led_target[BTN_NUM];
	u32 debounce_ms[BTN_NUM];
	unsigned long last_jiffies[BTN_NUM];
	unsigned int count[BTN_NUM];
	struct mutex lock;

	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *cdev_dev;
};

static int btn_get(struct button_dev_data *d, int id)
{
	if (!d)
		return -ENODEV;
	if (id < 0 || id >= BTN_NUM)
		return -EINVAL;

	return gpiod_get_value_cansleep(d->btn[id]);
}

static irqreturn_t btn_irq_thread(int irq, void *data)
{
	struct button_dev_data *d = data;
	unsigned long now = jiffies;
	int i;
	int val;
	int ret;

	for (i = 0; i < BTN_NUM; i++) {
		if (d->irq[i] != irq)
			continue;

		if (time_before(now,
				d->last_jiffies[i] +
				msecs_to_jiffies(d->debounce_ms[i])))
			return IRQ_HANDLED;

		d->last_jiffies[i] = now;

		val = btn_get(d, i);
		if (val < 0)
			return IRQ_HANDLED;

		/* active-low in DT -> logical 1 means pressed */
		if (val) {
			mutex_lock(&d->lock);
			d->count[i]++;
			mutex_unlock(&d->lock);

			ret = led_toggle(d->led_target[i]);
			if (ret)
				dev_err(d->dev,
					"button%d press, led_toggle failed: %d\n",
					i, ret);
			else
				dev_info(d->dev,
					 "button%d pressed -> toggle led%d (count=%u)\n",
					 i, d->led_target[i], d->count[i]);
		}

		return IRQ_HANDLED;
	}

	return IRQ_NONE;
}

static int button_open(struct inode *inode, struct file *file)
{
	struct button_dev_data *d;

	d = container_of(inode->i_cdev, struct button_dev_data, cdev);
	file->private_data = d;
	return 0;
}

static int button_release(struct inode *inode, struct file *file)
{
	return 0;
}

static ssize_t button_read(struct file *file, char __user *buf,
			   size_t count, loff_t *ppos)
{
	struct button_dev_data *d = file->private_data;
	char tmp[96];
	int len;
	int b0, b1;
	unsigned int c0, c1;

	b0 = btn_get(d, 0);
	b1 = btn_get(d, 1);
	if (b0 < 0 || b1 < 0)
		return -EIO;

	mutex_lock(&d->lock);
	c0 = d->count[0];
	c1 = d->count[1];
	mutex_unlock(&d->lock);

	len = scnprintf(tmp, sizeof(tmp),
			"btn0=%d btn1=%d count0=%u count1=%u\n",
			b0, b1, c0, c1);

	return simple_read_from_buffer(buf, count, ppos, tmp, len);
}

static ssize_t button_write(struct file *file, const char __user *buf,
			    size_t count, loff_t *ppos)
{
	struct button_dev_data *d = file->private_data;
	char kbuf[32];

	if (count == 0)
		return 0;
	if (count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	if (sysfs_streq(kbuf, "clear")) {
		mutex_lock(&d->lock);
		d->count[0] = 0;
		d->count[1] = 0;
		mutex_unlock(&d->lock);

		dev_info(d->dev, "button counters cleared\n");
		return count;
	}

	return -EINVAL;
}

static long button_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct button_dev_data *d = file->private_data;
	struct gpio_button_status st;
	int b0, b1;

	switch (cmd) {
	case BTN_IOCTL_GET_ALL:
		b0 = btn_get(d, 0);
		b1 = btn_get(d, 1);
		if (b0 < 0 || b1 < 0)
			return -EIO;

		st.btn0 = b0;
		st.btn1 = b1;

		mutex_lock(&d->lock);
		st.count0 = d->count[0];
		st.count1 = d->count[1];
		mutex_unlock(&d->lock);

		if (copy_to_user((void __user *)arg, &st, sizeof(st)))
			return -EFAULT;

		return 0;

	case BTN_IOCTL_CLEAR_COUNT:
		mutex_lock(&d->lock);
		d->count[0] = 0;
		d->count[1] = 0;
		mutex_unlock(&d->lock);

		dev_info(d->dev, "button counters cleared by ioctl\n");
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations button_fops = {
	.owner          = THIS_MODULE,
	.open           = button_open,
	.release        = button_release,
	.read           = button_read,
	.write          = button_write,
	.unlocked_ioctl = button_ioctl,
	.llseek         = noop_llseek,
};

static int button_chrdev_init(struct button_dev_data *d)
{
	int ret;

	ret = alloc_chrdev_region(&d->devt, 0, 1, BTN_NAME);
	if (ret)
		return ret;

	cdev_init(&d->cdev, &button_fops);
	d->cdev.owner = THIS_MODULE;

	ret = cdev_add(&d->cdev, d->devt, 1);
	if (ret)
		goto err_unreg;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	d->class = class_create(BTN_CLASS);
#else
	d->class = class_create(THIS_MODULE, BTN_CLASS);
#endif
	if (IS_ERR(d->class)) {
		ret = PTR_ERR(d->class);
		d->class = NULL;
		goto err_cdev;
	}

	d->cdev_dev = device_create(d->class, NULL, d->devt, NULL, BTN_NAME);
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

static void button_chrdev_deinit(struct button_dev_data *d)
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

static int button_probe(struct platform_device *pdev)
{
	struct button_dev_data *d;
	int count;
	int arr_count;
	int i;
	int ret;

	count = gpiod_count(&pdev->dev, "button");
	if (count < 0)
		return count;

	if (count != BTN_NUM) {
		dev_err(&pdev->dev, "need %d buttons in button-gpios, got %d\n",
			BTN_NUM, count);
		return -EINVAL;
	}

	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;

	d->dev = &pdev->dev;
	mutex_init(&d->lock);

	arr_count = of_property_count_elems_of_size(pdev->dev.of_node,
						    "led-targets", sizeof(u32));
	if (arr_count != BTN_NUM) {
		dev_err(&pdev->dev, "led-targets must have %d values\n", BTN_NUM);
		return -EINVAL;
	}

	ret = of_property_read_u32_array(pdev->dev.of_node, "led-targets",
					 d->led_target, BTN_NUM);
	if (ret)
		return ret;

	ret = of_property_read_u32_array(pdev->dev.of_node, "debounce-ms",
					 d->debounce_ms, BTN_NUM);
	if (ret) {
		for (i = 0; i < BTN_NUM; i++)
			d->debounce_ms[i] = DEF_DEBOUNCE_MS;
	}

	for (i = 0; i < BTN_NUM; i++) {
		if (d->led_target[i] >= LED_NUM) {
			dev_err(&pdev->dev, "invalid led-targets[%d]=%u\n",
				i, d->led_target[i]);
			return -EINVAL;
		}

		d->btn[i] = devm_gpiod_get_index(&pdev->dev, "button", i, GPIOD_IN);
		if (IS_ERR(d->btn[i])) {
			ret = PTR_ERR(d->btn[i]);
			dev_err(&pdev->dev, "cannot get button[%d]: %d\n", i, ret);
			return ret;
		}

		ret = gpiod_set_debounce(d->btn[i], d->debounce_ms[i] * 1000);
		if (ret && ret != -ENOTSUPP)
			dev_warn(&pdev->dev,
				 "set debounce for button[%d] failed: %d\n",
				 i, ret);

		d->irq[i] = gpiod_to_irq(d->btn[i]);
		if (d->irq[i] < 0) {
			dev_err(&pdev->dev, "cannot map irq for button[%d]: %d\n",
				i, d->irq[i]);
			return d->irq[i];
		}

		ret = devm_request_threaded_irq(&pdev->dev,
						d->irq[i],
						NULL,
						btn_irq_thread,
						IRQF_TRIGGER_RISING |
						IRQF_TRIGGER_FALLING |
						IRQF_ONESHOT,
						dev_name(&pdev->dev),
						d);
		if (ret) {
			dev_err(&pdev->dev, "cannot request irq for button[%d]: %d\n",
				i, ret);
			return ret;
		}
	}

	ret = button_chrdev_init(d);
	if (ret) {
		dev_err(&pdev->dev, "cannot create /dev/%s: %d\n", BTN_NAME, ret);
		return ret;
	}

	platform_set_drvdata(pdev, d);

	dev_info(&pdev->dev, "button driver loaded\n");
	dev_info(&pdev->dev, "/dev/%s ready\n", BTN_NAME);
	dev_info(&pdev->dev, "read : cat /dev/%s\n", BTN_NAME);
	dev_info(&pdev->dev, "write: echo clear > /dev/%s\n", BTN_NAME);
	dev_info(&pdev->dev, "ioctl: BTN_IOCTL_GET_ALL / BTN_IOCTL_CLEAR_COUNT\n");

	for (i = 0; i < BTN_NUM; i++)
		dev_info(&pdev->dev, "button%d -> led%d, debounce=%u ms\n",
			 i, d->led_target[i], d->debounce_ms[i]);

	return 0;
}

static void button_remove(struct platform_device *pdev)
{
	struct button_dev_data *d = platform_get_drvdata(pdev);

	button_chrdev_deinit(d);
	dev_info(&pdev->dev, "button driver removed\n");
}

static const struct of_device_id button_of_match[] = {
	{ .compatible = "gpio-demo,button" },
	{ }
};
MODULE_DEVICE_TABLE(of, button_of_match);

static struct platform_driver button_driver = {
	.probe  = button_probe,
	.remove = button_remove,
	.driver = {
		.name = "button_drv",
		.of_match_table = button_of_match,
	},
};

module_platform_driver(button_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("CongVT21");
MODULE_DESCRIPTION("2 button platform driver with one device file /dev/button_dev");
MODULE_SOFTDEP("pre: led_drv");
