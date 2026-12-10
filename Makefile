KERNEL_DIR ?= /root/gki
obj-m := freq_unlock.o
PWD := $(shell pwd)

all:
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) ARCH=arm64 CC=clang-22 CROSS_COMPILE=aarch64-linux-gnu- modules

clean:
	$(MAKE) -C $(KERNEL_DIR) M=$(PWD) clean
