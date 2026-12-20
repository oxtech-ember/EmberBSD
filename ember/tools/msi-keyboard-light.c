/*
 * Toggle the 24-zone MysticLight keyboard on the MSI Vector 17 A2XWJG.
 * The first run switches the light off. The next run restores the profile
 * that the keyboard saved. The program needs root for /dev/uhid*.
 * Build: cc -O2 -Wall -Wextra -Werror -o msi-keyboard-light msi-keyboard-light.c
 */
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <dev/usb/usb.h>
#include <dev/usb/usbhid.h>

#include <err.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int
open_report(int flags, int expected, struct usb_device_info *info)
{
	char path[32];

	for (int unit = 0; unit < 16; unit++) {
		int id, fd;

		snprintf(path, sizeof(path), "/dev/uhid%d", unit);
		fd = open(path, flags);
		if (fd < 0)
			continue;
		if (ioctl(fd, USB_GET_DEVICEINFO, info) == 0 &&
		    info->udi_vendorNo == 0x1462 &&
		    info->udi_productNo == 0x1603 &&
		    ioctl(fd, USB_GET_REPORT_ID, &id) == 0 && id == expected)
			return fd;
		close(fd);
	}
	errx(1, "no MS-1603 feature report %d among /dev/uhid*", expected);
}

static bool
command(int out, int in, const unsigned char *payload, size_t size)
{
	struct usb_ctl_report packet = { .ucr_report = UHID_FEATURE_REPORT };
	memcpy(packet.ucr_data, payload, size);
	if (ioctl(out, USB_SET_REPORT, &packet) == -1 ||
	    ioctl(in, USB_GET_REPORT, &packet) == -1) {
		warn("MS-1603 feature report");
		return false;
	}
	if (packet.ucr_data[0] != payload[0]) {
		warnx("MS-1603 did not acknowledge command %02x", payload[0]);
		return false;
	}
	return true;
}

int
main(void)
{
	static const unsigned char select24[] = {1, 0xff, 0xff, 0xff, 0};
	/* Volatile disable effect; the following reload restores the saved profile. */
	static const unsigned char off[] = {2, 0, 44, 1, 0, 0, 15, 1, 1,
	    0, 0, 0, 0, 100, 0, 0, 0};
	static const unsigned char reload[] = {0xb0};
	struct timeval boot;
	struct usb_device_info a, b;
	size_t len = sizeof(boot);
	char token[96], previous[96];
	ssize_t nread;
	char model[128];
	size_t model_len = sizeof(model);
	if (sysctlbyname("machdep.dmi.system-product", model, &model_len, NULL, 0) ||
	    strcmp(model, "Vector 17 HX AI A2XWJG") != 0)
		errx(1, "unsupported keyboard layout");
	if (sysctlbyname("kern.boottime", &boot, &len, NULL, 0))
		err(1, "kern.boottime");
	int state = open("/var/run/msi-keyboard-light.state",
	    O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
	if (state < 0 || flock(state, LOCK_EX) == -1)
		err(1, "keyboard light state");
	int in = open_report(O_RDONLY, 1, &a);
	int out = open_report(O_RDWR, 2, &b);
	if (a.udi_bus != b.udi_bus || a.udi_addr != b.udi_addr)
		errx(1, "reports belong to different devices");
	int size = snprintf(token, sizeof(token), "%lld %u %u\n",
	    (long long)boot.tv_sec, a.udi_bus, a.udi_addr);
	nread = pread(state, previous, sizeof(previous), 0);
	if (nread < 0)
		err(1, "read keyboard light state");
	if (nread == size && memcmp(previous, token, size) == 0) {
		if (!command(out, in, reload, sizeof(reload)))
			return 1;
		if (ftruncate(state, 0) == -1)
			err(1, "clear keyboard light state");
		puts("restored");
	} else {
		if (!command(out, in, select24, sizeof(select24)))
			return 1;
		if (!command(out, in, off, sizeof(off)) ||
		    pwrite(state, token, size, 0) != size || ftruncate(state, size) == -1) {
			(void)command(out, in, reload, sizeof(reload));
			return 1;
		}
		puts("off");
	}
	return 0;
}
