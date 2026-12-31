obj-m += ub320i_fw.o
obj-m += ub320i_crypto_kat.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD := $(shell pwd)
INSTALL_MOD_DIR ?= extra

# Forward optional Kbuild warning level (for example, W=1) to the kernel tree.
KBUILD_WARNINGS := $(if $(W),W=$(W))

.PHONY: all clean install uninstall

all:
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_WARNINGS) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	install -D -m 0644 ub320i_fw.ko /lib/modules/$(shell uname -r)/$(INSTALL_MOD_DIR)/ub320i_fw.ko
	install -D -m 0644 ../firmware/ub320i.fw /lib/firmware/ub320i.fw
	depmod -a

uninstall:
	rm -f /lib/modules/$(shell uname -r)/$(INSTALL_MOD_DIR)/ub320i_fw.ko /lib/firmware/ub320i.fw
	depmod -a
