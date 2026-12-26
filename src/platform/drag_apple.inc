// AppKit's NSDraggingSession from the C host. The session takes ownership of
// its dragging items, each with a file NSURL as its pasteboard writer.
#include <CoreGraphics/CoreGraphics.h>
#include <objc/message.h>
#include <objc/runtime.h>

#define SEND(result, ...) ((result (*)(id, SEL, ##__VA_ARGS__))objc_msgSend)
#define SEL_NAME(name) sel_registerName(name)
#define GET(obj, name) SEND(id)((id)(obj), SEL_NAME(name))

static unsigned long copy_mask(id self, SEL selector, id session, long context) {
    (void)self;
    (void)selector;
    (void)session;
    (void)context;
    return 1; // NSDragOperationCopy
}

static id drag_source(void) {
    static id source;
    if (!source) {
        Class cls = objc_allocateClassPair(objc_getClass("NSObject"), "WorkbenchDraggingSource", 0);
        if (!cls)
            return nil;
        class_addProtocol(cls, objc_getProtocol("NSDraggingSource"));
        class_addMethod(cls, SEL_NAME("draggingSession:sourceOperationMaskForDraggingContext:"),
                        (IMP)copy_mask, "Q@:@q");
        objc_registerClassPair(cls);
        source = GET(cls, "new");
    }
    return source;
}

static id string(const char *utf8) {
    return SEND(id, const char *)((id)objc_getClass("NSString"), SEL_NAME("stringWithUTF8String:"), utf8);
}

static bool start_native(int count, void *selection, NextPath next) {
    id pool = GET(objc_getClass("NSAutoreleasePool"), "new");
    id window =
        SDL_GetPointerProperty(SDL_GetWindowProperties(origin), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    id view = GET(window, "contentView");
    id event = GET(GET(objc_getClass("NSApplication"), "sharedApplication"), "currentEvent");
    id source = drag_source();
    id items = GET(objc_getClass("NSMutableArray"), "array");
    id image = SEND(id, id, id)((id)objc_getClass("NSImage"),
                                SEL_NAME("imageWithSystemSymbolName:accessibilityDescription:"),
                                string(count > 1 ? "doc.on.doc" : "doc"), nil);
    bool ok = false;
    if (!view || !event || !source || !image)
        goto done;
    CGPoint point = SEND(CGPoint)(event, SEL_NAME("locationInWindow"));
    point = SEND(CGPoint, CGPoint, id)(view, SEL_NAME("convertPoint:fromView:"), point, nil);
    CGRect frame = CGRectMake(point.x - 12, point.y - 12, 24, 24);
    for (int i = 0; i < count; ++i) {
        const char *path = next(selection);
        id name = path ? string(path) : nil;
        if (!name)
            goto done;
        id url = SEND(id, id, BOOL)((id)objc_getClass("NSURL"), SEL_NAME("fileURLWithPath:isDirectory:"),
                                    name, NO);
        if (!url)
            goto done;
        id item = SEND(id, id)(GET(objc_getClass("NSDraggingItem"), "alloc"),
                               SEL_NAME("initWithPasteboardWriter:"), url);
        if (!item)
            goto done;
        SEND(void, CGRect, id)(item, SEL_NAME("setDraggingFrame:contents:"), frame, image);
        SEND(void, id)(items, SEL_NAME("addObject:"), item);
        SEND(void)(item, SEL_NAME("release"));
    }
    ok = SEND(id, id, id, id)(view, SEL_NAME("beginDraggingSessionWithItems:event:source:"), items, event,
                              source) != nil;
done:
    SEND(void)(pool, SEL_NAME("drain"));
    return ok || SDL_SetError("Could not start a Finder file drag");
}

#undef GET
#undef SEL_NAME
#undef SEND
