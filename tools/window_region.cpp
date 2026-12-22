#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr int MaxWidth = 4096;
constexpr int MaxHeight = 2304;

bool displayError = false;

int recordDisplayError(Display *, XErrorEvent *)
{
    displayError = true;
    return 0;
}

int fail(const char *reason)
{
    std::fprintf(stderr, "%s\n", reason);
    return 1;
}

std::optional<unsigned long> unsignedArgument(const char *argument, unsigned long upperLimit)
{
    char *end = nullptr;
    const auto value = std::strtoul(argument, &end, 0);
    if (end == argument || *end != '\0' || value > upperLimit) {
        return std::nullopt;
    }
    return value;
}

bool hasExpectedPid(Display *display, Window window, unsigned long pid)
{
    const auto pidAtom = XInternAtom(display, "_NET_WM_PID", True);
    if (pidAtom == None) {
        return false;
    }
    Atom type = None;
    int format = 0;
    unsigned long count = 0;
    unsigned long remaining = 0;
    unsigned char *data = nullptr;
    const int status = XGetWindowProperty(display, window, pidAtom, 0, 1, False, XA_CARDINAL,
                                          &type, &format, &count, &remaining, &data);
    const bool matches = status == Success && type == XA_CARDINAL && format == 32 && count == 1 &&
        remaining == 0 && data && *reinterpret_cast<const unsigned long *>(data) == pid;
    if (data) {
        XFree(data);
    }
    return matches;
}

unsigned int sample8(unsigned long pixel, unsigned long mask)
{
    if (mask == 0) {
        return 0;
    }
    const auto shift = std::countr_zero(mask);
    return static_cast<unsigned int>((((pixel & mask) >> shift) * 255) / (mask >> shift));
}

int capture(Display *display, Window window, unsigned long pid, const std::array<int, 4> &region)
{
    int major = 0;
    int minor = 0;
    if (!XCompositeQueryVersion(display, &major, &minor) || (major == 0 && minor < 2)) {
        return fail("XComposite named pixmaps are unavailable.");
    }
    XWindowAttributes attributes = {};
    if (!hasExpectedPid(display, window, pid) || !XGetWindowAttributes(display, window, &attributes) ||
        displayError || attributes.root == window || attributes.c_class != InputOutput) {
        return fail("The selected game window is unavailable or changed.");
    }
    if (attributes.map_state != IsViewable) {
        return 2;
    }
    const auto [x, y, width, height] = region;
    if (width < 1 || height < 1 || width > MaxWidth || height > MaxHeight ||
        x + width > attributes.width || y + height > attributes.height) {
        return fail("Select a region no larger than 4096 by 2304 inside the game window.");
    }

    const Pixmap pixmap = XCompositeNameWindowPixmap(display, window);
    XSync(display, False);
    if (displayError || pixmap == None) {
        return fail("The compositor has no off-screen storage for this window.");
    }

    auto *source = XGetImage(display, pixmap, x + attributes.border_width, y + attributes.border_width,
                             static_cast<unsigned int>(width), static_cast<unsigned int>(height),
                             AllPlanes, ZPixmap);
    XFreePixmap(display, pixmap);
    if (!source || displayError) {
        if (source) {
            XDestroyImage(source);
        }
        return fail("The selected region changed or became unavailable.");
    }

    const auto *visual = attributes.visual;
    std::printf("P5\n%d %d\n255\n", width, height);
    std::array<unsigned char, MaxWidth> row = {};
    int result = 0;
    for (int i = 0; i < height; ++i) {
        for (int j = 0; j < width; ++j) {
            const auto pixel = XGetPixel(source, j, i);
            const auto gray = sample8(pixel, visual->red_mask) * 77 +
                sample8(pixel, visual->green_mask) * 150 + sample8(pixel, visual->blue_mask) * 29;
            row[j] = static_cast<unsigned char>(gray / 256);
        }
        if (std::fwrite(row.data(), 1, static_cast<std::size_t>(width), stdout) !=
            static_cast<std::size_t>(width)) {
            result = fail("Window region pipe closed.");
            break;
        }
    }
    XDestroyImage(source);
    return result;
}

} // namespace

int main(int argc, char **argv)
{
    struct stat output {};
    if (geteuid() == 0 || argc != 7 || fstat(STDOUT_FILENO, &output) != 0 || !S_ISFIFO(output.st_mode)) {
        return fail("Run unprivileged with a window ID, PID and four region coordinates, with output to a pipe.");
    }
    const auto window = unsignedArgument(argv[1], 0xffffffffUL);
    const auto pid = unsignedArgument(argv[2], 0x7fffffffUL);
    if (!window || !pid || *window == 0 || *pid == 0) {
        return fail("Invalid application window ID or PID.");
    }
    std::array<int, 4> region = {};
    for (int i = 0; i < 4; ++i) {
        const auto value = unsignedArgument(argv[i + 3], 30000);
        if (!value) {
            return fail("Invalid window-relative region.");
        }
        region[i] = static_cast<int>(*value);
    }

    Display *display = XOpenDisplay(nullptr);
    if (!display) {
        return fail("Failed to open the local X11 display.");
    }
    XSetErrorHandler(recordDisplayError);
    const int result = capture(display, *window, *pid, region);
    XCloseDisplay(display);
    return result;
}
