#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "host_time.h"
#include "link_config.h"
#include "serial_port.h"

static speed_t baud_constant(void)
{
    switch (LINK_BAUD) {
    case 115200: return B115200;
#ifdef B921600
    case 921600: return B921600;
#endif
#ifdef B1000000
    case 1000000: return B1000000;
#endif
#ifdef B1500000
    case 1500000: return B1500000;
#endif
#ifdef B2000000
    case 2000000: return B2000000;
#endif
#ifdef B3000000
    case 3000000: return B3000000;
#endif
    default: return 0;
    }
}

int serial_open(const char *path)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        perror(path);
        return -1;
    }
    struct termios settings;
    speed_t speed = baud_constant();
    if (!speed) {
        errno = EINVAL;
        goto failed_open;
    }
    if (tcgetattr(fd, &settings) < 0)
        goto failed_open;
    cfmakeraw(&settings);
    settings.c_cflag |= CLOCAL | CREAD;
    settings.c_cflag &= ~(CRTSCTS | HUPCL);
    settings.c_cc[VMIN] = 0;
    settings.c_cc[VTIME] = 0;
    if (cfsetispeed(&settings, speed) < 0 || cfsetospeed(&settings, speed) < 0 ||
        tcsetattr(fd, TCSANOW, &settings) < 0 || ioctl(fd, TIOCEXCL) < 0)
        goto failed_open;
    int lines = TIOCM_DTR | TIOCM_RTS;

    if (ioctl(fd, TIOCMBIC, &lines) < 0 && errno != ENOTTY)
        goto failed_open;
    if (tcflush(fd, TCIOFLUSH) < 0)
        goto failed_open;
    return fd;

failed_open:
    perror("serial setup");
    close(fd);
    return -1;
}


bool serial_write_all(int serial, const uint8_t *data, size_t size,
                       const volatile sig_atomic_t *running)
{
    size_t sent = 0;
    int64_t deadline = now_ms() + 3000;
    while (sent < size && *running) {
        ssize_t result = write(serial, data + sent, size - sent);
        if (result > 0) {
            sent += (size_t)result;
            continue;
        }
        if (result < 0 && errno == EINTR)
            continue;
        if (result < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            perror("serial write");
            return false;
        }
        if (now_ms() >= deadline) {
            fputs("Serial write timeout\n", stderr);
            return false;
        }
        struct pollfd fd = { .fd = serial, .events = POLLOUT };
        if (poll(&fd, 1, 100) < 0 && errno != EINTR) {
            perror("serial poll");
            return false;
        }
        if (fd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fputs("Serial disconnected\n", stderr);
            return false;
        }
    }
    return sent == size;
}


void serial_close(int fd)
{
    ioctl(fd, TIOCNXCL);
    close(fd);
}
