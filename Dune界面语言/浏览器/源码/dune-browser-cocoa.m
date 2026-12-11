/*
 * dune-browse 的 macOS 窗口后端
 *
 * 只做一件事：把浏览器合成好的 RGBA 位图交给 NSWindow 显示，并把鼠标、
 * 键盘、滚轮事件写回 Browser。页面本身仍然由 dune-ui 逐帧绘制，
 * 这里不存在 WebView、HTML 或 JavaScript。
 */
#import <Cocoa/Cocoa.h>

#include "dune-browser.h"

#include <stdlib.h>
#include <unistd.h>
#include <string.h>

static void free_rgba(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)data);
}

@interface DuneView : NSView <NSTextInputClient>
@property (nonatomic, assign) Browser *browser;
@property (nonatomic, assign) CGImageRef image;
@end

@implementation DuneView {
    NSRange _markedRange;
    NSRange _selectedRange;
    NSMutableAttributedString *_markedText;
}
- (BOOL)isOpaque { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)becomeFirstResponder { return YES; }
- (void)setImage:(CGImageRef)image {
    if (_image) CGImageRelease(_image);
    _image = image ? CGImageRetain(image) : NULL;
}
- (void)dealloc {
    if (_image) CGImageRelease(_image);
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;
    CGContextSaveGState(ctx);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    if (_image)
        CGContextDrawImage(
            ctx, CGRectMake(0, 0, self.bounds.size.width,
                            self.bounds.size.height),
            _image);
    CGContextRestoreGState(ctx);
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea *a in self.trackingAreas) [self removeTrackingArea:a];
    NSTrackingArea *area = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:(NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                      NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect)
               owner:self
            userInfo:nil];
    [self addTrackingArea:area];
}
- (void)updateMouse:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    Browser *b = self.browser;
    if (!b) return;
    b->mouse_x = (float)p.x;
    b->mouse_y = (float)(self.bounds.size.height - p.y);
}
- (void)mouseMoved:(NSEvent *)event { [self updateMouse:event]; }
- (void)mouseEntered:(NSEvent *)event { [self updateMouse:event]; }
- (void)mouseExited:(NSEvent *)event { (void)event; }
- (void)mouseDragged:(NSEvent *)event { [self updateMouse:event]; }
- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    [self updateMouse:event];
    Browser *b = self.browser;
    if (!b) return;
    b->mouse_down = true;
    b->mouse_pressed = true;
}
- (void)mouseUp:(NSEvent *)event {
    [self updateMouse:event];
    Browser *b = self.browser;
    if (!b) return;
    b->mouse_down = false;
    b->mouse_released = true;
}
- (void)scrollWheel:(NSEvent *)event {
    Browser *b = self.browser;
    if (!b) return;
    [self updateMouse:event];
    float d = (float)event.scrollingDeltaY;
    if (event.hasPreciseScrollingDeltas) d *= 0.6f;
    b->wheel += d;
}
- (void)setModifiers:(NSEvent *)event {
    Browser *b = self.browser;
    if (!b) return;
    NSEventModifierFlags f = event.modifierFlags;
    b->shift = (f & NSEventModifierFlagShift) != 0;
    b->ctrl = (f & NSEventModifierFlagControl) != 0;
    b->alt = (f & NSEventModifierFlagOption) != 0;
    b->cmd = (f & NSEventModifierFlagCommand) != 0;
}
- (void)flagsChanged:(NSEvent *)event { [self setModifiers:event]; }
- (void)keyDown:(NSEvent *)event {
    Browser *b = self.browser;
    if (!b) return;
    [self setModifiers:event];
    if (self.hasMarkedText) {
        [self interpretKeyEvents:@[ event ]];
        return;
    }
    unsigned short code = event.keyCode;
    const char *name = NULL;
    switch (code) {
        case 123: name = "left"; break;
        case 124: name = "right"; break;
        case 125: name = "down"; break;
        case 126: name = "up"; break;
        case 49: name = "space"; break;
        case 36: name = "enter"; break;
        case 53: name = "escape"; break;
        case 48: name = "tab"; break;
        case 51: name = "backspace"; break;
        case 117: name = "delete"; break;
        case 115: name = "home"; break;
        case 119: name = "end"; break;
        case 116: name = "pageup"; break;
        case 121: name = "pagedown"; break;
        default: break;
    }
    if (!name) {
        [self interpretKeyEvents:@[ event ]];
        return;
    }
    snprintf(b->key, sizeof(b->key), "%s", name);
}
- (void)keyUp:(NSEvent *)event { [self setModifiers:event]; }

/* ---- NSTextInputClient：让系统输入法可以输入中文 ---- */
- (BOOL)hasMarkedText { return _markedText.length > 0; }
- (NSRange)markedRange {
    return self.hasMarkedText ? _markedRange : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange { return _selectedRange; }
- (void)setMarkedText:(id)string
        selectedRange:(NSRange)selectedRange
     replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    if ([string isKindOfClass:[NSAttributedString class]])
        _markedText = [[NSMutableAttributedString alloc] initWithAttributedString:string];
    else
        _markedText = [[NSMutableAttributedString alloc] initWithString:string];
    _markedRange = NSMakeRange(0, _markedText.length);
    _selectedRange = selectedRange;
}
- (void)unmarkText {
    _markedText = nil;
    _markedRange = NSMakeRange(NSNotFound, 0);
    _selectedRange = NSMakeRange(0, 0);
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
                                                actualRange:(NSRangePointer)actualRange {
    (void)range;
    (void)actualRange;
    return nil;
}
- (NSArray<NSString *> *)validAttributesForMarkedText { return @[]; }
- (NSRect)firstRectForCharacterRange:(NSRange)range
                         actualRange:(NSRangePointer)actualRange {
    (void)range;
    (void)actualRange;
    Browser *b = self.browser;
    if (!b) return NSZeroRect;
    NSPoint p = NSMakePoint(b->mouse_x, self.bounds.size.height - b->mouse_y);
    NSRect local = NSMakeRect(p.x, p.y, 1, 18);
    NSRect window = [self convertRect:local toView:nil];
    return [self.window convertRectToScreen:window];
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return 0;
}
- (void)insertText:(id)string {
    [self insertText:string replacementRange:NSMakeRange(NSNotFound, 0)];
}
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    NSString *text = [string isKindOfClass:[NSAttributedString class]]
                         ? [string string]
                         : (NSString *)string;
    if (text.length == 0) return;
    Browser *b = self.browser;
    if (b) snprintf(b->key, sizeof(b->key), "%s", [text UTF8String]);
    [self unmarkText];
}
- (void)doCommandBySelector:(SEL)selector {
    (void)selector;
}
@end

@interface DuneCocoaHost : NSObject <NSWindowDelegate>
@property (nonatomic, assign) Browser *b;
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) DuneView *view;
@property (nonatomic, assign) BOOL ready;
@property (nonatomic, assign) double lastPresent;
@end

@implementation DuneCocoaHost
- (void)setup {
    Browser *b = self.b;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];

    NSMenu *menubar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [menubar addItem:appItem];
    [NSApp setMainMenu:menubar];
    NSMenu *appMenu = [[NSMenu alloc] init];
    NSMenuItem *quitItem = [[NSMenuItem alloc]
        initWithTitle:@"退出 Dune 浏览器"
               action:@selector(terminate:)
        keyEquivalent:@"q"];
    [appMenu addItem:quitItem];
    [appItem setSubmenu:appMenu];

    NSRect rect = NSMakeRect(0, 0, b->win_w, b->win_h);
    NSWindowStyleMask style = NSWindowStyleMaskTitled |
                              NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable |
                              NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:rect
                                              styleMask:style
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    [self.window setTitle:@"Dune 浏览器"];
    [self.window setBackgroundColor:[NSColor colorWithCalibratedRed:0.04
                                                             green:0.05
                                                              blue:0.06
                                                             alpha:1]];
    [self.window setAcceptsMouseMovedEvents:YES];
    [self.window setDelegate:self];
    [self.window center];

    self.view = [[DuneView alloc] initWithFrame:rect];
    self.view.browser = b;
    [self.window setContentView:self.view];
    [self.window makeKeyAndOrderFront:nil];
    [self.window makeFirstResponder:self.view];
    [NSApp activateIgnoringOtherApps:YES];
    self.ready = YES;

    NSSize content = self.window.contentView.bounds.size;
    browser_resize(b, (int)content.width, (int)content.height, b->dpr);
}

- (void)presentCanvas:(DuneCanvas *)canvas {
    if (!canvas || !self.view) return;
    int w = canvas->w, h = canvas->h;
    size_t count = (size_t)w * (size_t)h;
    CGDataProviderRef provider = CGDataProviderCreateWithData(
        NULL, canvas->pixels, count * 4, NULL);
    if (!provider) return;
    static CGColorSpaceRef space = NULL;
    if (!space) space = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = CGImageCreate(
        (size_t)w, (size_t)h, 8, 32, (size_t)w * 4, space,
        kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little,
        provider, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    if (image) {
        self.view.image = image;
        CGImageRelease(image);
        [self.view setNeedsDisplay:YES];
        [self.view display];
    }
}

- (BOOL)pump {
    Browser *b = self.b;
    @autoreleasepool {
        for (;;) {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:[NSDate distantPast]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (!e) break;
            [NSApp sendEvent:e];
            if (b->quit) break;
        }
        [NSApp updateWindows];
    }
    return !b->quit;
}

- (void)teardown {
    if (self.window) {
        [self.window setDelegate:nil];
        [self.window close];
    }
    self.window = nil;
    self.view = nil;
    [NSApp stop:nil];
}

- (BOOL)windowShouldClose:(id)sender {
    (void)sender;
    if (self.b) self.b->quit = true;
    return YES;
}

- (void)windowDidResize:(NSNotification *)notification {
    (void)notification;
    if (!self.b || !self.window) return;
    NSSize content = self.window.contentView.bounds.size;
    /* 画布即将重建，先让视图放下指向旧像素的 CGImage。 */
    self.view.image = NULL;
    browser_resize(self.b, (int)content.width, (int)content.height,
                   self.b->dpr);
}
@end

static bool cocoa_pump(Browser *b) {
    DuneCocoaHost *backend = (__bridge DuneCocoaHost *)b->backend->ctx;
    return [backend pump] ? true : false;
}

static void cocoa_present(Browser *b, DuneCanvas *window) {
    DuneCocoaHost *backend = (__bridge DuneCocoaHost *)b->backend->ctx;
    [backend presentCanvas:window];
    if (b->current_title[0]) {
        NSString *t = [NSString stringWithUTF8String:b->current_title];
        if (t) [backend.window setTitle:t];
    }
    double now = CFAbsoluteTimeGetCurrent();
    if (backend.lastPresent > 0) {
        double dt = now - backend.lastPresent;
        double target = 1.0 / 60.0;
        if (dt < target) usleep((useconds_t)((target - dt) * 1000000.0));
    }
    backend.lastPresent = CFAbsoluteTimeGetCurrent();
}

static void cocoa_open_url(Browser *b, const char *url) {
    (void)b;
    if (!url) return;
    @autoreleasepool {
        NSString *s = [NSString stringWithUTF8String:url];
        if (s) {
            NSURL *u = [NSURL URLWithString:s];
            if (u) [[NSWorkspace sharedWorkspace] openURL:u];
        }
    }
}

static void cocoa_shutdown(Browser *b) {
    BrowserBackend *be = b->backend;
    if (!be) return;
    DuneCocoaHost *backend = (__bridge_transfer DuneCocoaHost *)be->ctx;
    [backend teardown];
    b->backend = NULL;
    free(be);
}

BrowserBackend *browser_backend_cocoa(Browser *b) {
    @autoreleasepool {
        DuneCocoaHost *backend = [[DuneCocoaHost alloc] init];
        backend.b = b;
        [backend setup];
        if (!backend.ready) return NULL;
        BrowserBackend *be = (BrowserBackend *)calloc(1, sizeof(*be));
        if (!be) return NULL;
        be->ctx = (__bridge_retained void *)backend;
        be->pump = cocoa_pump;
        be->present = cocoa_present;
        be->open_url = cocoa_open_url;
        be->shutdown = cocoa_shutdown;
        be->headless = false;
        b->headless = false;
        return be;
    }
}
