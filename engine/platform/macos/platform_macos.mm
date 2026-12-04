#define GL_SILENCE_DEPRECATION
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0
#import <Cocoa/Cocoa.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>

#include "base/log.h"
#include "platform/gl_window.h"
#include "platform/machines.h"
#include "platform/posix/platform_posix.h"

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// Closing the window, or quitting from the menu, only asks: the engine decides when.
@interface NexgenDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
{
@public
    bool quit;
    bool focused;
    bool resized;
    void (*dropped)(const char* path, void* user);
    void* droppedUser;
}
@end

@implementation NexgenDelegate

- (BOOL)windowShouldClose:(NSWindow*)sender
{
    (void)sender;
    quit = true;
    return NO;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    (void)sender;
    quit = true;
    return NSTerminateCancel;
}

- (void)windowDidBecomeKey:(NSNotification*)notification
{
    (void)notification;
    focused = true;
}

- (void)windowDidResignKey:(NSNotification*)notification
{
    (void)notification;
    focused = false;
}

// The window passes these on to its delegate.
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    (void)sender;
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    NSArray* files = [[sender draggingPasteboard] readObjectsForClasses:@[ [NSURL class] ] options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }];
    NSUInteger count = [files count] < 64 ? [files count] : 64;
    for (NSUInteger i = 0; i < count && dropped; i++)
    {
        dropped([[(NSURL*)[files objectAtIndex:i] path] fileSystemRepresentation], droppedUser);
    }
    return count > 0;
}

- (void)windowDidResize:(NSNotification*)notification
{
    (void)notification;
    resized = true;
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
    (void)notification;
    resized = true;
}

@end

namespace nx
{
    namespace
    {
        // By where the key is, as macOS numbers them.
        Key translateKey(unsigned short code)
        {
            static const struct { unsigned short code; Key key; } map[] = {
                { 0, Key::A }, { 11, Key::B }, { 8, Key::C }, { 2, Key::D }, { 14, Key::E }, { 3, Key::F }, { 5, Key::G }, { 4, Key::H }, { 34, Key::I },
                { 38, Key::J }, { 40, Key::K }, { 37, Key::L }, { 46, Key::M }, { 45, Key::N }, { 31, Key::O }, { 35, Key::P }, { 12, Key::Q }, { 15, Key::R },
                { 1, Key::S }, { 17, Key::T }, { 32, Key::U }, { 9, Key::V }, { 13, Key::W }, { 7, Key::X }, { 16, Key::Y }, { 6, Key::Z },
                { 29, Key::Num0 }, { 18, Key::Num1 }, { 19, Key::Num2 }, { 20, Key::Num3 }, { 21, Key::Num4 }, { 23, Key::Num5 }, { 22, Key::Num6 },
                { 26, Key::Num7 }, { 28, Key::Num8 }, { 25, Key::Num9 },
                { 126, Key::Up }, { 125, Key::Down }, { 123, Key::Left }, { 124, Key::Right }, { 49, Key::Space }, { 36, Key::Enter }, { 76, Key::Enter },
                { 53, Key::Escape }, { 48, Key::Tab }, { 51, Key::Backspace },
            };
            for (const auto& m : map)
            {
                if (m.code == code)
                {
                    return m.key;
                }
            }
            return Key::None;
        }

        class PlatformMacOS final : public PlatformPosix
        {
            // --- The system's own: its panels, its notices, its voice, staying awake ---
        public:
            std::string chooseFile(const char* title, const char* kinds, bool save, const char* suggested) override
            {
                NSMutableArray<NSString*>* endings = [NSMutableArray array];
                for (NSString* e in [[NSString stringWithUTF8String:kinds ? kinds : ""] componentsSeparatedByString:@";"])
                {
                    if (e.length)
                    {
                        [endings addObject:e];
                    }
                }
                NSSavePanel* panel = save ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
                panel.title = [NSString stringWithUTF8String:title ? title : ""];
                if (endings.count)
                {
                    panel.allowedFileTypes = endings;
                }
                if (save && suggested)
                {
                    panel.nameFieldStringValue = [NSString stringWithUTF8String:suggested];
                }
                if ([panel runModal] != NSModalResponseOK || panel.URL == nil)
                {
                    return {};
                }
                const std::string path = panel.URL.path.UTF8String;
                if (save)
                {
                    m_chosen = path;
                    return panel.URL.lastPathComponent.UTF8String;
                }
                const std::string name = keepOwn(path.c_str(), false);
                return name.empty() ? std::string() : "own:" + name;
            }

            std::vector<std::string> chooseFolder(const char* title) override
            {
                NSOpenPanel* panel = [NSOpenPanel openPanel];
                panel.title = [NSString stringWithUTF8String:title ? title : ""];
                panel.canChooseDirectories = YES;
                panel.canChooseFiles = NO;
                if ([panel runModal] != NSModalResponseOK || panel.URL == nil)
                {
                    return {};
                }
                return keepFolder(panel.URL.path.UTF8String);
            }

            bool writeChosen(const void* data, size_t size) override
            {
                FILE* file = m_chosen.empty() ? nullptr : fopen(m_chosen.c_str(), "wb");
                if (file == nullptr)
                {
                    return false;
                }
                const bool fine = fwrite(data, 1, size, file) == size;
                return fclose(file) == 0 && fine;
            }

            bool notify(const char* title, const char* text) override
            {
                // As a script asks it, through the system's own runner, the words passed apart from it.
                return runAway({ "osascript", "-e", "on run argv", "-e", "display notification (item 2 of argv) with title (item 1 of argv)", "-e", "end run",
                                 title ? title : "", text ? text : "" });
            }

            void keepAwake(bool on) override
            {
                if (on && m_awake == 0)
                {
                    IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR("Nexgen"), &m_awake);
                }
                else if (!on && m_awake)
                {
                    IOPMAssertionRelease(m_awake);
                    m_awake = 0;
                }
            }

            bool say(const char* text) override
            {
                if (m_voice == nil)
                {
                    m_voice = [[NSSpeechSynthesizer alloc] init];
                }
                [m_voice stopSpeaking];
                return [m_voice startSpeakingString:[NSString stringWithUTF8String:text ? text : ""]];
            }

            void stopSaying() override { [m_voice stopSpeaking]; }

        private:
            std::string m_chosen;
            IOPMAssertionID m_awake = 0;
            NSSpeechSynthesizer* m_voice = nil;

        public:
            ~PlatformMacOS() override
            {
                @autoreleasepool
                {
                    for (PadHaptics& h : m_haptics)
                    {
                        stopHaptics(h);
                    }
                    if (m_context)
                    {
                        [NSOpenGLContext clearCurrentContext];
                        [m_context clearDrawable];
                        [m_context release];
                    }
                    if (m_window)
                    {
                        [m_window setDelegate:nil];
                        [m_window close];
                        [m_window release];
                    }
                    if (m_delegate)
                    {
                        [NSApp setDelegate:nil];
                        [m_delegate release];
                    }
                }
                if (m_library)
                {
                    dlclose(m_library);
                }
            }

            bool init()
            {
                char program[kMaxPath] = {};
                char base[kMaxPath] = {};
                u32 size = sizeof(program);
                if (_NSGetExecutablePath(program, &size) != 0 || realpath(program, base) == nullptr)
                {
                    NX_ERROR("cannot find the program's folder");
                    return false;
                }
                if (char* slash = strrchr(base, '/'))
                {
                    *slash = 0;
                }
                // Inside an application bundle the media is with its other resources.
                char media[kMaxPath];
                const char* tail = "/Contents/MacOS";
                const size_t length = strlen(base);
                const bool bundle = length > strlen(tail) && strcmp(base + length - strlen(tail), tail) == 0;
                snprintf(media, sizeof(media), "%s%s", base, bundle ? "/../Resources/media" : "/media");
                // A game's media beside the application (as cook new puts it) is the game, over the bundle's own.
                char beside[kMaxPath];
                struct stat info;
                if (bundle && snprintf(beside, sizeof(beside), "%s/../../../media/game.json", base) < static_cast<int>(sizeof(beside)) &&
                    stat(beside, &info) == 0)
                {
                    snprintf(media, sizeof(media), "%s/../../../media", base);
                }
                char saves[kMaxPath];
                const char* home = getenv("HOME");
                snprintf(saves, sizeof(saves), "%s/Library/Application Support/Nexgen", home ? home : "/tmp");
                return setFolders(media, saves);
            }

            bool openWindow(const WindowDesc& desc) override
            {
                @autoreleasepool
                {
                    [NSApplication sharedApplication];
                    m_delegate = [[NexgenDelegate alloc] init];
                    [NSApp setDelegate:m_delegate];
                    [NSApp setActivationPolicy:desc.hidden ? NSApplicationActivationPolicyProhibited : NSApplicationActivationPolicyRegular];
                    makeMenu();
                    [NSApp finishLaunching];

                    const NSRect frame = NSMakeRect(0, 0, desc.width, desc.height);
                    const NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
                    m_window = [[NSWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
                    if (m_window == nil)
                    {
                        NX_ERROR("cannot open a window");
                        return false;
                    }
                    [m_window setReleasedWhenClosed:NO];
                    [m_window setTitle:[NSString stringWithUTF8String:desc.title]];
                    [m_window setDelegate:m_delegate];
                    [m_window setAcceptsMouseMovedEvents:YES];
                    m_delegate->dropped = [](const char* path, void* user) { static_cast<PlatformMacOS*>(user)->keepOwn(path); };
                    m_delegate->droppedUser = this;
                    [m_window registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
                    [m_window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
                    // Real pixels on a Retina screen, except when hidden, where the size should be exact.
                    [[m_window contentView] setWantsBestResolutionOpenGLSurface:desc.hidden ? NO : YES];
                    [m_window center];
                    if (!desc.hidden)
                    {
                        [m_window makeKeyAndOrderFront:nil];
                        [NSApp activateIgnoringOtherApps:YES];
                    }
                    m_hidden = desc.hidden;
                    // OpenGL's context only if OpenGL starts: otherwise the view is Metal's.
                    m_native.gl.user = this;
                    m_native.gl.start = [](void* self) { return static_cast<PlatformMacOS*>(self)->createContext(); };
                    m_native.gl.load = [](const char* function) { return dlsym(RTLD_DEFAULT, function); };
                    m_native.gl.size = [](void* self, u32& width, u32& height) { static_cast<PlatformMacOS*>(self)->pixelSize(width, height); };
                    m_native.view = [m_window contentView];
                    m_native.hidden = m_hidden;
                    return true;
                }
            }

            void* nativeWindow() override { return m_window ? &m_native : nullptr; }

            bool pumpEvents() override
            {
                @autoreleasepool
                {
                    if (m_window)
                    {
                        m_input.settle();
                        NSEvent* event = nil;
                        while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES]) != nil)
                        {
                            handle(event);
                        }
                        if (!m_delegate->focused)
                        {
                            // Key-ups go elsewhere, so nothing may stay held.
                            m_input.releaseAll();
                        }
                        if (m_pointer != nil && m_delegate->focused && !m_locked)
                        {
                            [m_pointer set];
                        }
                        if (m_delegate->resized)
                        {
                            m_delegate->resized = false;
                            [m_context update];
                        }
                    }
                    readPads();
                }
                return true;
            }

            u32 displayCount() override
            {
                const NSUInteger count = [[NSScreen screens] count];
                return count ? static_cast<u32>(count) : 1;
            }

            bool displaySize(u32 index, u32& width, u32& height) override
            {
                NSArray<NSScreen*>* screens = [NSScreen screens];
                if (index >= [screens count])
                {
                    return false;
                }
                NSScreen* screen = screens[index];
                const CGFloat scale = [screen backingScaleFactor] > 0 ? [screen backingScaleFactor] : 1;
                width = static_cast<u32>([screen frame].size.width * scale);
                height = static_cast<u32>([screen frame].size.height * scale);
                return true;
            }

            u32 currentDisplay() override
            {
                NSScreen* screen = m_window ? [m_window screen] : nil;
                const NSUInteger at = screen ? [[NSScreen screens] indexOfObject:screen] : NSNotFound;
                return at == NSNotFound ? 0 : static_cast<u32>(at);
            }

            float dpiScale() override
            {
                const CGFloat scale = m_window ? [m_window backingScaleFactor] : [[NSScreen mainScreen] backingScaleFactor];
                return scale > 0 ? static_cast<float>(scale) : 1.0f;
            }

            bool takeClose() override
            {
                if (m_delegate == nil || !m_delegate->quit)
                {
                    return false;
                }
                m_delegate->quit = false;
                return true;
            }

            const InputState& input() const override { return m_input; }
            const char* name() const override { return "macOS"; }

            bool setFullscreen(bool on) override
            {
                if (m_window == nil || m_hidden)
                {
                    return false;
                }
                if (on != fullscreen())
                {
                    [m_window toggleFullScreen:nil];
                }
                return true;
            }

            bool fullscreen() const override { return m_window != nil && ([m_window styleMask] & NSWindowStyleMaskFullScreen) != 0; }

            void setTitle(const char* text) override
            {
                if (m_window != nil)
                {
                    [m_window setTitle:[NSString stringWithUTF8String:text]];
                }
            }

            // The pointer put where it is asked, in pixels from the top left of the view: the whole desktop's points
            // from the top left of the main display, as Quartz has them.
            bool movePointer(float x, float y) override
            {
                if (m_window == nil)
                {
                    return false;
                }
                NSView* view = [m_window contentView];
                const NSPoint inView = [view convertPointFromBacking:NSMakePoint(x, [view convertRectToBacking:[view bounds]].size.height - y)];
                const NSPoint inWindow = [view convertPoint:inView toView:nil];
                const NSRect onScreen = [m_window convertRectToScreen:NSMakeRect(inWindow.x, inWindow.y, 0, 0)];
                const CGFloat top = [[[NSScreen screens] firstObject] frame].size.height;
                CGWarpMouseCursorPosition(CGPointMake(onScreen.origin.x, top - onScreen.origin.y));
                CGAssociateMouseAndMouseCursorPosition(true);
                return true;
            }

            // The application's picture in the Dock.
            bool setIcon(const u8* rgba, u32 width, u32 height) override
            {
                if (rgba == nullptr || width == 0 || height == 0)
                {
                    return false;
                }
                NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width pixelsHigh:height bitsPerSample:8 samplesPerPixel:4
                                                                                  hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:width * 4 bitsPerPixel:32];
                if (rep == nil)
                {
                    return false;
                }
                memcpy([rep bitmapData], rgba, static_cast<size_t>(width) * height * 4);
                NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(width, height)];
                [image addRepresentation:rep];
                [NSApp setApplicationIconImage:image];
                [image release];
                [rep release];
                return true;
            }

            // Its top left on the desktop, in points, from the top left of the main display.
            bool windowPlace(int& x, int& y) override
            {
                if (m_window == nil)
                {
                    return false;
                }
                const NSRect frame = [m_window frame];
                const CGFloat top = [[[NSScreen screens] firstObject] frame].size.height;
                x = static_cast<int>(frame.origin.x);
                y = static_cast<int>(top - frame.origin.y - frame.size.height);
                return true;
            }

            // Enough of its top to take hold of, on a display that is there, as on Windows. Places are in points, from the
            // first display's top left; its size is in pixels, taken as points here, which only makes the strip wider.
            bool onScreen(int x, int y, u32 width, u32 height) const override
            {
                const CGFloat top = [[[NSScreen screens] firstObject] frame].size.height;
                const NSRect strip = NSMakeRect(x, top - y - 40, width, 40);
                for (NSScreen* screen in [NSScreen screens])
                {
                    if (NSIntersectsRect(strip, [screen frame]))
                    {
                        return height > 0;
                    }
                }
                return false;
            }

            bool setWindowPlace(int x, int y) override
            {
                if (m_window == nil || fullscreen())
                {
                    return false;
                }
                const CGFloat top = [[[NSScreen screens] firstObject] frame].size.height;
                [m_window setFrameTopLeftPoint:NSMakePoint(x, top - y)];
                return true;
            }

            bool setMinimumSize(u32 width, u32 height) override
            {
                if (m_window == nil)
                {
                    return false;
                }
                const CGFloat scale = [m_window backingScaleFactor] > 0 ? [m_window backingScaleFactor] : 1;
                [m_window setContentMinSize:NSMakeSize(width / scale, height / scale)];
                return true;
            }

            bool setMaximised(bool on) override
            {
                if (m_window == nil || fullscreen())
                {
                    return false;
                }
                if (static_cast<bool>([m_window isZoomed]) != on)
                {
                    [m_window zoom:nil];
                }
                return true;
            }

            bool maximised() const override { return m_window != nil && [m_window isZoomed]; }

            float refreshRate() override
            {
                NSScreen* screen = m_window != nil ? [m_window screen] : [NSScreen mainScreen];
                NSNumber* number = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
                if (number == nil)
                {
                    return 0;
                }
                CGDisplayModeRef mode = CGDisplayCopyDisplayMode(static_cast<CGDirectDisplayID>([number unsignedIntValue]));
                const double rate = mode ? CGDisplayModeGetRefreshRate(mode) : 0;
                if (mode)
                {
                    CGDisplayModeRelease(mode);
                }
                return static_cast<float>(rate);
            }

            bool setWindowSize(u32 width, u32 height) override
            {
                if (m_window == nil || fullscreen() || width < 64 || height < 64)
                {
                    return false;
                }
                // In points: what the backing scale makes pixels of.
                const CGFloat scale = [m_window backingScaleFactor] > 0 ? [m_window backingScaleFactor] : 1;
                [m_window setContentSize:NSMakeSize(width / scale, height / scale)];
                return true;
            }

            void setPointer(PointerShape shape) override
            {
                NSCursor* const shapes[] = { [NSCursor arrowCursor], [NSCursor pointingHandCursor], [NSCursor IBeamCursor], [NSCursor crosshairCursor], [NSCursor arrowCursor],
                                             [NSCursor openHandCursor], [NSCursor resizeLeftRightCursor], [NSCursor resizeUpDownCursor], [NSCursor operationNotAllowedCursor] };
                m_shape = shape;
                m_pointer = shapes[static_cast<u32>(shape) < 9 ? static_cast<u32>(shape) : 0];
                [m_pointer set];
            }

            // A cursor of the picture, kept until another is chosen.
            bool setPointerPicture(const u8* rgba, u32 width, u32 height, u32 hotX, u32 hotY) override
            {
                if (m_picture != nil)
                {
                    [m_picture release];
                    m_picture = nil;
                }
                if (rgba == nullptr)
                {
                    setPointer(m_shape);
                    return true;
                }
                @autoreleasepool
                {
                    NSBitmapImageRep* rep = [[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width pixelsHigh:height bitsPerSample:8 samplesPerPixel:4
                                                                                       hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
                                                                                   bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:width * 4 bitsPerPixel:32] autorelease];
                    if (rep == nil || [rep bitmapData] == nullptr)
                    {
                        return false;
                    }
                    memcpy([rep bitmapData], rgba, static_cast<size_t>(width) * height * 4);
                    NSImage* image = [[[NSImage alloc] initWithSize:NSMakeSize(width, height)] autorelease];
                    [image addRepresentation:rep];
                    m_picture = [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(hotX, hotY)];
                }
                if (m_picture == nil)
                {
                    return false;
                }
                m_pointer = m_picture;
                [m_pointer set];
                return true;
            }

            bool focused() const override { return m_window != nil && [m_window isKeyWindow]; }

            bool showMessage(const char* title, const char* text, bool question) override
            {
                if (m_hidden)
                {
                    return false;
                }
                @autoreleasepool
                {
                    NSAlert* alert = [[[NSAlert alloc] init] autorelease];
                    [alert setMessageText:[NSString stringWithUTF8String:title]];
                    [alert setInformativeText:[NSString stringWithUTF8String:text]];
                    [alert addButtonWithTitle:question ? @"Yes" : @"OK"];
                    if (question)
                    {
                        [alert addButtonWithTitle:@"No"];
                    }
                    return [alert runModal] == NSAlertFirstButtonReturn;
                }
            }

            bool clipboard(std::string& text) override
            {
                if (m_hidden)
                {
                    return false;
                }
                text = mac::clipboard();
                return true;
            }

            bool setClipboard(const char* text) override { return !m_hidden && mac::setClipboard(text); }

            std::string locale() override
            {
                @autoreleasepool
                {
                    NSString* name = [[NSLocale currentLocale] localeIdentifier];
                    std::string out = name ? [name UTF8String] : "";
                    for (char& c : out)
                    {
                        c = c == '_' ? '-' : c;
                    }
                    const size_t at = out.find('@');
                    return at == std::string::npos ? out : out.substr(0, at);
                }
            }

        private:
            static void makeMenu()
            {
                NSMenu* bar = [[[NSMenu alloc] init] autorelease];
                NSMenuItem* item = [[[NSMenuItem alloc] init] autorelease];
                [bar addItem:item];
                NSMenu* menu = [[[NSMenu alloc] init] autorelease];
                [menu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
                [item setSubmenu:menu];
                [NSApp setMainMenu:bar];
            }

            bool createContext()
            {
                const NSOpenGLPixelFormatAttribute attributes[] = {
                    NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersion3_2Core, NSOpenGLPFADoubleBuffer, NSOpenGLPFAColorSize, 24, NSOpenGLPFAAllowOfflineRenderers, 0
                };
                NSOpenGLPixelFormat* format = [[[NSOpenGLPixelFormat alloc] initWithAttributes:attributes] autorelease];
                m_context = format ? [[NSOpenGLContext alloc] initWithFormat:format shareContext:nil] : nil;
                m_library = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY);
                if (m_context == nil || m_library == nullptr)
                {
                    NX_ERROR("OpenGL 3.3 is needed");
                    return false;
                }
                // Deprecated with the rest of OpenGL, but under a warning of its own.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                [m_context setView:[m_window contentView]];
#pragma clang diagnostic pop
                [m_context makeCurrentContext];
                const GLint interval = m_hidden ? 0 : 1;
                [m_context setValues:&interval forParameter:NSOpenGLContextParameterSwapInterval];
                m_native.gl.wait = [](void* self, bool on)
                {
                    PlatformMacOS* p = static_cast<PlatformMacOS*>(self);
                    const GLint every = on && !p->m_hidden ? 1 : 0;
                    [p->m_context setValues:&every forParameter:NSOpenGLContextParameterSwapInterval];
                };
                m_native.gl.swap = [](void* self) { [static_cast<PlatformMacOS*>(self)->m_context flushBuffer]; };
                return true;
            }

            void pixelSize(u32& width, u32& height)
            {
                NSView* view = [m_window contentView];
                const NSRect bounds = m_hidden ? [view bounds] : [view convertRectToBacking:[view bounds]];
                const bool gone = !m_hidden && [m_window isMiniaturized];
                width = gone ? 0 : static_cast<u32>(bounds.size.width);
                height = gone ? 0 : static_cast<u32>(bounds.size.height);
            }

            void handle(NSEvent* event)
            {
                const NSEventType type = [event type];
                switch (type)
                {
                case NSEventTypeKeyDown:
                case NSEventTypeKeyUp:
                    // A menu shortcut isn't a key press; anything else would beep if it were passed on.
                    if (type == NSEventTypeKeyDown && ([event modifierFlags] & NSEventModifierFlagCommand))
                    {
                        break;
                    }
                    m_input.press(translateKey([event keyCode]), type == NSEventTypeKeyDown);
                    if (type == NSEventTypeKeyDown)
                    {
                        NSString* text = [event characters];
                        for (NSUInteger i = 0; i < [text length]; i++)
                        {
                            const unichar c = [text characterAtIndex:i];
                            // The arrows and others are in here too, from F700 up; and Delete is 7F.
                            if (c < 0xD800)
                            {
                                m_input.type(c == 0x7F ? 8 : c);
                            }
                        }
                    }
                    return;
                case NSEventTypeFlagsChanged:
                    m_input.press(Key::Shift, ([event modifierFlags] & NSEventModifierFlagShift) != 0);
                    m_input.press(Key::Control, ([event modifierFlags] & NSEventModifierFlagControl) != 0);
                    break;
                case NSEventTypeMouseMoved:
                case NSEventTypeLeftMouseDragged:
                case NSEventTypeRightMouseDragged:
                case NSEventTypeOtherMouseDragged:
                    moveMouse(event);
                    break;
                case NSEventTypeLeftMouseDown:
                case NSEventTypeLeftMouseUp:
                    press(event, 0, type == NSEventTypeLeftMouseDown);
                    break;
                case NSEventTypeRightMouseDown:
                case NSEventTypeRightMouseUp:
                    press(event, 1, type == NSEventTypeRightMouseDown);
                    break;
                case NSEventTypeOtherMouseDown:
                case NSEventTypeOtherMouseUp:
                {
                    // The middle, then back and forward.
                    const NSInteger number = [event buttonNumber];
                    press(event, number == 3 ? 3 : number == 4 ? 4 : 2, type == NSEventTypeOtherMouseDown);
                    break;
                }
                case NSEventTypeScrollWheel:
                {
                    const CGFloat by = [event hasPreciseScrollingDeltas] ? 10 : 1;
                    m_input.wheel += static_cast<float>([event scrollingDeltaY] / by);
                    m_input.wheelX -= static_cast<float>([event scrollingDeltaX] / by);
                    break;
                }
                default:
                    break;
                }
                [NSApp sendEvent:event];
            }

            // Through the pad's own haptics: one continuous buzz, as strong as the stronger motor, sharper the more of it
            // is the light one.
            void rumble(u32 pad, float heavy, float light) override
            {
                if (pad >= kMaxPads)
                {
                    return;
                }
                @autoreleasepool
                {
                    PadHaptics& h = m_haptics[pad];
                    GCController* controller = controllerAt(pad);
                    if (controller != h.controller)
                    {
                        stopHaptics(h);
                        h.controller = controller;
                    }
                    const float level = heavy > light ? heavy : light;
                    if (level <= 0)
                    {
                        if (h.player)
                        {
                            [h.player stopAtTime:0 error:nil];
                            [h.player release];
                            h.player = nil;
                        }
                        return;
                    }
                    if (controller == nil || [controller haptics] == nil)
                    {
                        return;
                    }
                    if (h.engine == nil)
                    {
                        CHHapticEngine* engine = [[controller haptics] createEngineWithLocality:GCHapticsLocalityDefault];
                        if (engine == nil || ![engine startAndReturnError:nil])
                        {
                            return;
                        }
                        h.engine = [engine retain];
                    }
                    if (h.player == nil)
                    {
                        CHHapticEventParameter* strength = [[[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1] autorelease];
                        CHHapticEventParameter* sharpness = [[[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticSharpness value:0.5f] autorelease];
                        CHHapticEvent* buzz = [[[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:@[ strength, sharpness ] relativeTime:0 duration:30] autorelease];
                        CHHapticPattern* pattern = [[[CHHapticPattern alloc] initWithEvents:@[ buzz ] parameters:@[] error:nil] autorelease];
                        id<CHHapticAdvancedPatternPlayer> player = pattern ? [h.engine createAdvancedPlayerWithPattern:pattern error:nil] : nil;
                        if (player == nil)
                        {
                            return;
                        }
                        [player setLoopEnabled:YES];
                        if (![player startAtTime:0 error:nil])
                        {
                            return;
                        }
                        h.player = [player retain];
                    }
                    const float total = heavy + light;
                    CHHapticDynamicParameter* strength = [[[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:level relativeTime:0] autorelease];
                    CHHapticDynamicParameter* sharpness = [[[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticSharpnessControl value:total > 0 ? (light - heavy) / total * 0.5f : 0 relativeTime:0] autorelease];
                    if (![h.player sendParameters:@[ strength, sharpness ] atTime:0 error:nil])
                    {
                        // The engine stopped by itself, as it may: made again next time.
                        stopHaptics(h);
                    }
                }
            }

            void lockMouse(bool on) override
            {
                if (on == m_locked || m_window == nil)
                {
                    return;
                }
                m_locked = on;
                // The pointer stays where it is, and moving the mouse only tells how far.
                CGAssociateMouseAndMouseCursorPosition(on ? false : true);
                if (on)
                {
                    [NSCursor hide];
                }
                else
                {
                    [NSCursor unhide];
                }
            }

            void moveMouse(NSEvent* event)
            {
                m_input.turnX += static_cast<float>([event deltaX]);
                m_input.turnY += static_cast<float>([event deltaY]);
                NSView* view = [m_window contentView];
                const NSPoint at = [view convertPointToBacking:[view convertPoint:[event locationInWindow] fromView:nil]];
                u32 width = 0, height = 0;
                pixelSize(width, height);
                m_input.hasMouse = true;
                m_input.mouseX = static_cast<float>(at.x);
                m_input.mouseY = static_cast<float>(height) - static_cast<float>(at.y);
            }

            void press(NSEvent* event, u32 button, bool down)
            {
                // Not on the title bar.
                NSView* view = [m_window contentView];
                const NSPoint at = [view convertPoint:[event locationInWindow] fromView:nil];
                if (!down || NSPointInRect(at, [view bounds]))
                {
                    m_input.pressButton(button, down);
                }
            }

            void readPads()
            {
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    m_input.pads[i] = {};
                    m_input.namePad(i, "");
                }
                u32 next = 0;
                for (GCController* controller in [GCController controllers])
                {
                    GCExtendedGamepad* source = [controller extendedGamepad];
                    if (source == nil || next == kMaxPads)
                    {
                        continue;
                    }
                    m_input.namePad(next, [controller vendorName] ? [[controller vendorName] UTF8String] : "Gamepad");
                    Gamepad& pad = m_input.pads[next++];
                    pad.connected = true;
                    // A pad works only while the window is in front.
                    if (m_delegate == nil || !m_delegate->focused)
                    {
                        continue;
                    }
                    const auto set = [&](GCControllerButtonInput* button, Button b) { pad.buttons |= button != nil && [button isPressed] ? 1u << static_cast<u32>(b) : 0; };
                    set([[source dpad] up], Button::Up);
                    set([[source dpad] down], Button::Down);
                    set([[source dpad] left], Button::Left);
                    set([[source dpad] right], Button::Right);
                    set([source buttonMenu], Button::Start);
                    set([source buttonOptions], Button::Back);
                    set([source leftThumbstickButton], Button::LeftStick);
                    set([source rightThumbstickButton], Button::RightStick);
                    set([source buttonA], Button::A);
                    set([source buttonB], Button::B);
                    set([source buttonX], Button::X);
                    set([source buttonY], Button::Y);
                    set([source leftShoulder], Button::LeftShoulder);
                    set([source rightShoulder], Button::RightShoulder);
                    pad.leftX = removeDeadZone([[[source leftThumbstick] xAxis] value]);
                    pad.leftY = removeDeadZone([[[source leftThumbstick] yAxis] value]);
                    pad.rightX = removeDeadZone([[[source rightThumbstick] xAxis] value]);
                    pad.rightY = removeDeadZone([[[source rightThumbstick] yAxis] value]);
                    pad.leftTrigger = [[source leftTrigger] value];
                    pad.rightTrigger = [[source rightTrigger] value];
                }
            }

            NexgenDelegate* m_delegate = nil;
            struct PadHaptics
            {
                GCController* controller = nil;   // which it was made for: only compared, not kept
                CHHapticEngine* engine = nil;
                id<CHHapticAdvancedPatternPlayer> player = nil;
            };
            PadHaptics m_haptics[kMaxPads];

            // The same order as readPads gives them.
            int padBattery(u32 pad) const override
            {
                @autoreleasepool
                {
                    GCController* controller = pad < kMaxPads ? controllerAt(pad) : nil;
                    GCDeviceBattery* battery = controller != nil ? [controller battery] : nil;
                    if (battery == nil || [battery batteryState] == GCDeviceBatteryStateUnknown)
                    {
                        return -1;
                    }
                    return static_cast<int>([battery batteryLevel] * 100.0f + 0.5f);
                }
            }

            static GCController* controllerAt(u32 pad)
            {
                u32 next = 0;
                for (GCController* controller in [GCController controllers])
                {
                    if ([controller extendedGamepad] != nil && next++ == pad)
                    {
                        return controller;
                    }
                }
                return nil;
            }

            static void stopHaptics(PadHaptics& h)
            {
                if (h.player)
                {
                    [h.player stopAtTime:0 error:nil];
                    [h.player release];
                }
                if (h.engine)
                {
                    [h.engine stopWithCompletionHandler:nil];
                    [h.engine release];
                }
                h = PadHaptics();
            }
            NSWindow* m_window = nil;
            NSOpenGLContext* m_context = nil;
            NSCursor* m_pointer = nil;
            NSCursor* m_picture = nil;   // made of a script's picture, ours to release
            PointerShape m_shape = PointerShape::Arrow;
            void* m_library = nullptr;
            MacWindow m_native;
            InputState m_input;
            bool m_locked = false;
        bool m_hidden = false;
        };
    }

    Platform* createPlatform()
    {
        PlatformMacOS* platform = create<PlatformMacOS>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}
