obj-m = hw2.o
target = hw2
KDIR := /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)

default:
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	rmmod $(target)
	insmod $(target).ko
first:
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	insmod $(target).ko
git:
	git pull
	$(MAKE) -C $(KDIR) M=$(PWD) modules
	rmmod $(target)
	insmod $(target).ko
clean:
	rm -rf *.ko *.mod *.mod.* .*.cmd *.o *.symvers *.order
