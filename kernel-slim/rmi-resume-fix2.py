#!/usr/bin/python3
# rmi_i2c restart v2: right after power-up the controller's bootloader is still checking CRCs (F01
# status code 6 / 4) and ignores a reset; it then idles in the bootloader (status 0x40). Wait for the
# check, reset, verify the firmware runs (bootloader bit clear), retry for up to ~2 s.
import re, sys
p = "/root/slim-src/drivers/input/rmi4/rmi_i2c.c"
s = open(p).read()
if "restart v2" in s:
    print("already patched"); sys.exit(0)
start = s.index("static void rmi_i2c_restart_after_powerup(struct rmi_i2c_xport *rmi_i2c)")
end = s.index("\n}\n", start) + 3
new = r'''static void rmi_i2c_restart_after_powerup(struct rmi_i2c_xport *rmi_i2c)
{
	/* restart v2: wait for the bootloader's CRC check, reset, verify, retry */
	struct rmi_device *rmi_dev = rmi_i2c->xport.rmi_dev;
	struct rmi_driver_data *data = dev_get_drvdata(&rmi_dev->dev);
	u8 status, first;
	int ret, i, resets = 0;

	if (!data || !data->f01_container || !rmi_dev->driver || !rmi_dev->driver->reset_handler)
		return;
	ret = rmi_read(rmi_dev, data->f01_container->fd.data_base_addr, &first);
	if (ret || !(first & BIT(6)))
		return;
	status = first;
	for (i = 0; i < 40 && (status & BIT(6)); i++) {
		if ((status & 0x0f) != 6 && !(i % 4)) {	/* not "CRC in progress": (re)send the reset */
			rmi_write(rmi_dev, data->f01_container->fd.command_base_addr, 0x01);
			resets++;
		}
		msleep(50);
		if (rmi_read(rmi_dev, data->f01_container->fd.data_base_addr, &status))
			status = BIT(6);
	}
	if (status & BIT(6)) {
		dev_warn(&rmi_i2c->client->dev,
			 "controller stuck in bootloader after power-up (status %#04x -> %#04x, %d resets)\n",
			 first, status, resets);
		return;
	}
	dev_info(&rmi_i2c->client->dev, "controller restarted after power-up (status %#04x -> %#04x, %d resets, %d ms)\n",
		 first, status, resets, i * 50);
	msleep(50);
	ret = rmi_dev->driver->reset_handler(rmi_dev);
	if (ret)
		dev_warn(&rmi_i2c->client->dev, "reset handler failed: %d\n", ret);
}
'''
s = s[:start] + new + s[end:]
open(p, "w").write(s)
print("patched")
