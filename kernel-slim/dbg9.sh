cd /root/slim-src/drivers/input/rmi4
sed -n '/^static int rmi_i2c_suspend/,/^}/p;/^static int rmi_i2c_resume/,/^}/p' rmi_i2c.c
grep -n "startup_delay\|reset_handler\|rmi_driver_resume\|int rmi_driver_resume" rmi_i2c.c rmi_driver.c rmi_driver.h | head -20
sed -n '/^int rmi_driver_resume/,/^}/p' rmi_driver.c
sed -n '/^static int rmi_driver_reset_handler/,/^}/p' rmi_driver.c
