#include "ui/OsFileDrag.h"

#if defined(__linux__)

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#undef None
#undef Status
#undef Success
#undef Above
#undef Below
#undef Always

namespace retrocap {

namespace {

constexpr long kXdndVersion = 5;

struct XdndAtoms {
    Atom aware = 0;
    Atom selection = 0;
    Atom enter = 0;
    Atom position = 0;
    Atom status = 0;
    Atom leave = 0;
    Atom drop = 0;
    Atom finished = 0;
    Atom actionCopy = 0;
    Atom uriList = 0;
    Atom targets = 0;
};

XdndAtoms internXdndAtoms(Display* dpy) noexcept {
    XdndAtoms a{};
    a.aware = XInternAtom(dpy, "XdndAware", False);
    a.selection = XInternAtom(dpy, "XdndSelection", False);
    a.enter = XInternAtom(dpy, "XdndEnter", False);
    a.position = XInternAtom(dpy, "XdndPosition", False);
    a.status = XInternAtom(dpy, "XdndStatus", False);
    a.leave = XInternAtom(dpy, "XdndLeave", False);
    a.drop = XInternAtom(dpy, "XdndDrop", False);
    a.finished = XInternAtom(dpy, "XdndFinished", False);
    a.actionCopy = XInternAtom(dpy, "XdndActionCopy", False);
    a.uriList = XInternAtom(dpy, "text/uri-list", False);
    a.targets = XInternAtom(dpy, "TARGETS", False);
    return a;
}

long queryXdndVersion(Display* dpy, Window win, Atom awareAtom) noexcept {
    Atom actualType = 0;
    int actualFormat = 0;
    unsigned long nItems = 0;
    unsigned long bytesAfter = 0;
    unsigned char* data = nullptr;
    const int rc = XGetWindowProperty(dpy, win, awareAtom, 0, 1, False, XA_ATOM,
                                      &actualType, &actualFormat, &nItems, &bytesAfter, &data);
    long version = 0;
    if (rc == 0 && data && nItems >= 1 && actualFormat == 32) {
        version = static_cast<long>(*reinterpret_cast<unsigned long*>(data));
    }
    if (data) {
        XFree(data);
    }
    return version;
}

Window findXdndTarget(Display* dpy, Window root, int rootX, int rootY, Atom awareAtom, long& outVersion) noexcept {
    outVersion = 0;
    Window parent = root;
    int cx = rootX;
    int cy = rootY;
    Window best = 0;
    long bestVer = 0;

    for (int depth = 0; depth < 32; ++depth) {
        Window child = 0;
        int tx = 0;
        int ty = 0;
        if (!XTranslateCoordinates(dpy, parent, parent, cx, cy, &tx, &ty, &child)) {
            break;
        }
        if (child == 0) {
            break;
        }
        const long ver = queryXdndVersion(dpy, child, awareAtom);
        if (ver > 0) {
            best = child;
            bestVer = ver;
            break;
        }
        int nextX = 0;
        int nextY = 0;
        Window dummy = 0;
        if (!XTranslateCoordinates(dpy, parent, child, cx, cy, &nextX, &nextY, &dummy)) {
            break;
        }
        parent = child;
        cx = nextX;
        cy = nextY;
    }

    outVersion = bestVer;
    return best;
}

void sendXdndClientMsg(Display* dpy, Window target, Atom msgType,
                       long d0, long d1, long d2, long d3, long d4) noexcept {
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.display = dpy;
    ev.xclient.window = target;
    ev.xclient.message_type = msgType;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = d0;
    ev.xclient.data.l[1] = d1;
    ev.xclient.data.l[2] = d2;
    ev.xclient.data.l[3] = d3;
    ev.xclient.data.l[4] = d4;
    XSendEvent(dpy, target, False, NoEventMask, &ev);
}

void handleSelectionRequest(Display* dpy, const XSelectionRequestEvent& req,
                            const XdndAtoms& atoms, const std::string& uriList) noexcept {
    XEvent reply{};
    reply.xselection.type = SelectionNotify;
    reply.xselection.display = dpy;
    reply.xselection.requestor = req.requestor;
    reply.xselection.selection = req.selection;
    reply.xselection.target = req.target;
    reply.xselection.property = req.property ? req.property : req.target;
    reply.xselection.time = req.time;

    if (req.target == atoms.targets) {
        Atom supported[2] = { atoms.targets, atoms.uriList };
        XChangeProperty(dpy, req.requestor, reply.xselection.property, XA_ATOM, 32,
                        PropModeReplace, reinterpret_cast<const unsigned char*>(supported), 2);
    } else if (req.target == atoms.uriList) {
        XChangeProperty(dpy, req.requestor, reply.xselection.property, atoms.uriList, 8,
                        PropModeReplace, reinterpret_cast<const unsigned char*>(uriList.data()),
                        static_cast<int>(uriList.size()));
    } else {
        reply.xselection.property = 0;
    }

    XSendEvent(dpy, req.requestor, False, 0, &reply);
    XFlush(dpy);
}

} // namespace

FileDragOutcome startOsFileDragX11(_XDisplay* display,
                                   unsigned long sourceWindow,
                                   const std::vector<std::string>& utf8FilePaths) noexcept {
    if (!display || sourceWindow == 0 || utf8FilePaths.empty()) {
        return FileDragOutcome::Failed;
    }

    try {
        Display* dpy = display;
        const Window srcWin = static_cast<Window>(sourceWindow);
        const Window root = DefaultRootWindow(dpy);
        const std::string uriList = formatFileUriList(utf8FilePaths);
        if (uriList.empty()) {
            return FileDragOutcome::Failed;
        }

        const XdndAtoms atoms = internXdndAtoms(dpy);
        XSetSelectionOwner(dpy, atoms.selection, srcWin, CurrentTime);
        if (XGetSelectionOwner(dpy, atoms.selection) != srcWin) {
            return FileDragOutcome::Failed;
        }

        const int grabRc = XGrabPointer(
            dpy, srcWin, False,
            ButtonMotionMask | ButtonReleaseMask,
            GrabModeAsync, GrabModeAsync,
            0, 0, CurrentTime);
        if (grabRc != GrabSuccess) {
            return FileDragOutcome::Failed;
        }

        Window currentTarget = 0;
        long currentVersion = 0;
        bool targetAccepts = false;
        bool released = false;
        bool cancelled = false;
        Time lastTime = CurrentTime;

        while (!released && !cancelled) {
            XEvent ev{};
            XNextEvent(dpy, &ev);
            switch (ev.type) {
                case MotionNotify: {
                    lastTime = ev.xmotion.time;
                    long newVer = 0;
                    const Window hit = findXdndTarget(dpy, root, ev.xmotion.x_root, ev.xmotion.y_root,
                                                      atoms.aware, newVer);
                    if (hit != currentTarget) {
                        if (currentTarget != 0) {
                            sendXdndClientMsg(dpy, currentTarget, atoms.leave,
                                              static_cast<long>(srcWin), 0, 0, 0, 0);
                        }
                        currentTarget = hit;
                        currentVersion = std::min(newVer, kXdndVersion);
                        targetAccepts = false;
                        if (currentTarget != 0) {
                            const long flags = (currentVersion << 24);
                            sendXdndClientMsg(dpy, currentTarget, atoms.enter,
                                              static_cast<long>(srcWin), flags,
                                              static_cast<long>(atoms.uriList), 0, 0);
                        }
                    }
                    if (currentTarget != 0) {
                        const long packedPos =
                            ((static_cast<long>(ev.xmotion.x_root) & 0xFFFF) << 16) |
                            (static_cast<long>(ev.xmotion.y_root) & 0xFFFF);
                        sendXdndClientMsg(dpy, currentTarget, atoms.position,
                                          static_cast<long>(srcWin), 0, packedPos,
                                          static_cast<long>(ev.xmotion.time),
                                          static_cast<long>(atoms.actionCopy));
                    }
                    XFlush(dpy);
                    break;
                }
                case ButtonRelease:
                    if (ev.xbutton.button == Button1) {
                        lastTime = ev.xbutton.time;
                        released = true;
                    }
                    break;
                case SelectionRequest:
                    if (ev.xselectionrequest.selection == atoms.selection) {
                        handleSelectionRequest(dpy, ev.xselectionrequest, atoms, uriList);
                    }
                    break;
                case ClientMessage:
                    if (ev.xclient.message_type == atoms.status &&
                        static_cast<Window>(ev.xclient.data.l[0]) == currentTarget) {
                        targetAccepts = (ev.xclient.data.l[1] & 1L) != 0;
                    }
                    break;
                case KeyPress:
                    cancelled = true;
                    break;
                default:
                    break;
            }
        }

        XUngrabPointer(dpy, CurrentTime);
        XFlush(dpy);

        if (cancelled || currentTarget == 0 || !targetAccepts) {
            if (currentTarget != 0) {
                sendXdndClientMsg(dpy, currentTarget, atoms.leave,
                                  static_cast<long>(srcWin), 0, 0, 0, 0);
                XFlush(dpy);
            }
            return FileDragOutcome::Cancelled;
        }

        sendXdndClientMsg(dpy, currentTarget, atoms.drop,
                          static_cast<long>(srcWin), 0,
                          static_cast<long>(lastTime), 0, 0);
        XFlush(dpy);

        bool finished = false;
        bool dropAccepted = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (!finished && std::chrono::steady_clock::now() < deadline) {
            if (XPending(dpy) > 0) {
                XEvent ev{};
                XNextEvent(dpy, &ev);
                if (ev.type == SelectionRequest && ev.xselectionrequest.selection == atoms.selection) {
                    handleSelectionRequest(dpy, ev.xselectionrequest, atoms, uriList);
                } else if (ev.type == ClientMessage && ev.xclient.message_type == atoms.finished) {
                    finished = true;
                    dropAccepted = (currentVersion < 5) || ((ev.xclient.data.l[1] & 1L) != 0);
                }
            } else {
                XFlush(dpy);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        return (finished && dropAccepted) ? FileDragOutcome::Dropped : FileDragOutcome::Cancelled;
    } catch (...) {
        return FileDragOutcome::Failed;
    }
}

} // namespace retrocap

#endif // __linux__
