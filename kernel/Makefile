obj-m += ub320i_fw.o
obj-m += ub320i_crypto_kat.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)
INSTALL_MOD_DIR ?= extra

.PHONY: all clean install

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	install -D -m 0644 ub320i_fw.ko /lib/modules/$(shell uname -r)/$(INSTALL_MOD_DIR)/ub320i_fw.ko
	install -D -m 0644 ../firmware/ub320i.fw /lib/firmware/ub320i.fw
	depmod -a
