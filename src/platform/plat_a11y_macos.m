// Part 22: NSAccessibility bridge. The SDL window's content view gets one
// NSAccessibilityElement per published node, so VoiceOver can read and
// press Clack's custom-drawn controls. Manual retain/release (no ARC), like
// the rest of the project's Objective-C.
#include "platform/plat_a11y.h"

#import <AppKit/AppKit.h>
#include <stdatomic.h>

// VoiceOver presses arrive on the main thread inside the event pump; the
// index is read back by the same thread.
static atomic_long g_pending_press = -1;

@interface ClackA11yElement : NSAccessibilityElement
@property(nonatomic) NSInteger nodeIndex;
@end

@implementation ClackA11yElement
- (BOOL)accessibilityPerformPress {
    atomic_store(&g_pending_press, (long)self.nodeIndex);
    // Wake the event loop: the app sleeps in SDL_WaitEvent while idle.
    NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0
                                          data1:0
                                          data2:0];
    [NSApp postEvent:wake atStart:NO];
    return YES;
}
@end

static NSMutableArray<ClackA11yElement *> *g_elements;

bool plat_a11y_is_supported(void) {
    return true;
}

bool plat_a11y_screen_reader_active(void) {
    return [[NSWorkspace sharedWorkspace] isVoiceOverEnabled];
}

static NSAccessibilityRole plat_a11y_role(PlatA11yRole role) {
    switch (role) {
    case PLAT_A11Y_BUTTON:      return NSAccessibilityButtonRole;
    case PLAT_A11Y_TAB:         return NSAccessibilityRadioButtonRole;
    case PLAT_A11Y_TEXT_FIELD:  return NSAccessibilityTextFieldRole;
    case PLAT_A11Y_STATIC_TEXT: return NSAccessibilityStaticTextRole;
    }
    return NSAccessibilityUnknownRole;
}

static void plat_a11y_fill(ClackA11yElement *el, const PlatA11yNode *node, NSView *view, NSInteger index) {
    el.nodeIndex = index;
    [el setAccessibilityParent:view];
    [el setAccessibilityRole:plat_a11y_role(node->role)];
    NSString *label = [NSString stringWithUTF8String:(node->label != NULL) ? node->label : ""];
    if (label == nil) {
        label = @"";  // Invalid UTF-8 cannot reach here, but never pass nil.
    }
    if (node->role == PLAT_A11Y_STATIC_TEXT) {
        [el setAccessibilityValue:label];
        [el setAccessibilityLabel:nil];
    } else {
        [el setAccessibilityLabel:label];
    }
    // The content view is not flipped: AppKit's origin is bottom-left.
    CGFloat height = view.bounds.size.height;
    NSRect frame = NSMakeRect(node->x, height - node->y - node->h, node->w, node->h);
    [el setAccessibilityFrameInParentSpace:frame];
    [el setAccessibilityFocused:node->is_focused];
}

ErrCode plat_a11y_publish(void *native_window, const PlatA11yNode *nodes, size_t count) {
    NSWindow *window = (__bridge NSWindow *)native_window;
    NSView *view = window.contentView;
    if (view == nil || (nodes == NULL && count > 0)) {
        return ERR_INVALID_ARG;
    }
    if (g_elements == nil) {
        g_elements = [[NSMutableArray alloc] init];
    }
    // Elements are reused by index so VoiceOver keeps its place.
    while (g_elements.count < count) {
        ClackA11yElement *el = [[ClackA11yElement alloc] init];
        [g_elements addObject:el];
        [el release];
    }
    BOOL is_resized = g_elements.count != count;
    if (is_resized) {
        [g_elements removeObjectsInRange:NSMakeRange(count, g_elements.count - count)];
    }
    ClackA11yElement *focused = nil;
    for (size_t i = 0; i < count; i++) {
        plat_a11y_fill(g_elements[i], &nodes[i], view, (NSInteger)i);
        focused = nodes[i].is_focused ? g_elements[i] : focused;
    }
    [view setAccessibilityChildren:g_elements];
    if (focused != nil) {
        NSAccessibilityPostNotification(focused, NSAccessibilityFocusedUIElementChangedNotification);
    } else if (is_resized) {
        NSAccessibilityPostNotification(view, NSAccessibilityLayoutChangedNotification);
    }
    return ERR_OK;
}

bool plat_a11y_take_press(size_t *out_index) {
    long index = atomic_exchange(&g_pending_press, -1);
    if (index < 0 || out_index == NULL) {
        return false;
    }
    *out_index = (size_t)index;
    return true;
}

void plat_a11y_announce(void *native_window, const char *text) {
    NSWindow *window = (__bridge NSWindow *)native_window;
    NSString *message = [NSString stringWithUTF8String:(text != NULL) ? text : ""];
    if (window == nil || message == nil || message.length == 0) {
        return;
    }
    NSDictionary *info = @{
        NSAccessibilityAnnouncementKey : message,
        NSAccessibilityPriorityKey : @(NSAccessibilityPriorityMedium),
    };
    NSAccessibilityPostNotificationWithUserInfo(window, NSAccessibilityAnnouncementRequestedNotification, info);
}

void plat_a11y_detach(void *native_window) {
    NSWindow *window = (__bridge NSWindow *)native_window;
    if (window.contentView != nil) {
        [window.contentView setAccessibilityChildren:nil];
    }
    [g_elements release];
    g_elements = nil;
}
