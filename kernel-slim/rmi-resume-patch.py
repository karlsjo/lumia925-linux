#!/usr/bin/python3
# rmi_i2c: after the supplies come back on resume, the Lumia 925's Synaptics PLG0168-02 stays in its
# bootloader (F01 status 0x44: flash-prog bit + config CRC error). Soft-reset it and run the driver's
# reset handler (re-reads the IRQ mask, re-applies the function configs) before the normal resume.
# Patches /root/slim-src/drivers/input/rmi4/rmi_i2c.c (backup .pre-lumia).
import shutil, sys
p = "/root/slim-src/drivers/input/rmi4/rmi_i2c.c"
s = open(p).read()
if "rmi_i2c_restart_after_powerup" in s:
    print("already patched"); sys.exit(0)
shutil.copy(p, p + ".pre-lumia")

helper = '''
/*
 * Lumia 925: the supplies are switched off in suspend, and after the cold power-up this controller's
 * firmware stays in its bootloader (F01 device status: flash-prog bit, config CRC error). A soft
 * reset starts the firmware; the driver's reset handler then restores the IRQ mask and configuration.
 */
static void rmi_i2c_restart_after_powerup(struct rmi_i2c_xport *rmi_i2c)
{
	struct rmi_device *rmi_dev = rmi_i2c->xport.rmi_dev;
	struct rmi_driver_data *data = dev_get_drvdata(&rmi_dev->dev);
	u8 status;
	int ret;

	if (!data || !data->f01_container || !rmi_dev->driver || !rmi_dev->driver->reset_handler)
		return;
	ret = rmi_read(rmi_dev, data->f01_container->fd.data_base_addr, &status);
	if (ret || !(status & BIT(6)))
		return;
	dev_info(&rmi_i2c->client->dev, "controller in bootloader after power-up (status %#04x), resetting\\n",
		 status);
	rmi_write(rmi_dev, data->f01_container->fd.command_base_addr, 0x01);	/* F01 device reset */
	msleep(100);
	ret = rmi_dev->driver->reset_handler(rmi_dev);
	if (ret)
		dev_warn(&rmi_i2c->client->dev, "reset handler failed: %d\\n", ret);
}

static int rmi_i2c_suspend(struct device *dev)'''
assert s.count("static int rmi_i2c_suspend(struct device *dev)") == 1
s = s.replace("\nstatic int rmi_i2c_suspend(struct device *dev)", helper, 1)

old = """	msleep(rmi_i2c->startup_delay);

	ret = rmi_driver_resume(rmi_i2c->xport.rmi_dev, true);"""
assert s.count(old) == 1, "system resume block"
s = s.replace(old, """	msleep(rmi_i2c->startup_delay);
	rmi_i2c_restart_after_powerup(rmi_i2c);

	ret = rmi_driver_resume(rmi_i2c->xport.rmi_dev, true);""", 1)

if '#include "rmi_driver.h"' not in s:
    s = s.replace('#include "rmi_driver.h"', '#include "rmi_driver.h"', 1)
open(p, "w").write(s)
print("patched")
