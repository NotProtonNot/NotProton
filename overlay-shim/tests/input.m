// Checks that -[WineApplication sendEvent:] drops game input while the overlay is open.
#import "../overlay_shim.m"
#import "check.h"

@interface WineApplication : NSObject
@property(nonatomic) int delivered;
- (void)sendEvent:(id)event;
@end

@implementation WineApplication
- (void)sendEvent:(id)event {
	(void)event;
	self.delivered++;
}
@end

@interface TestEvent : NSObject
@property(nonatomic) NSUInteger type;
@end
@implementation TestEvent
@end

@interface GCMouseInput : NSObject
@property(nonatomic, copy) mouse_moved mouseMovedHandler;
@end
@implementation GCMouseInput
@end

static NSArray *mice;

@interface GCMouse : NSObject
@property(nonatomic, retain) GCMouseInput *mouseInput;
+ (NSArray *)mice;
@end
@implementation GCMouse
+ (NSArray *)mice {
	return mice;
}
@end

static int moves;

static GCMouse *new_mouse(void)
{
	GCMouse *mouse = [[GCMouse alloc] init];
	mouse.mouseInput = [[[GCMouseInput alloc] init] autorelease];
	return mouse;
}

static void listen_to(GCMouse *mouse)
{
	mouse.mouseInput.mouseMovedHandler = ^(id input, float x, float y) {
		(void)input;
		moves += x == 3 && y == 4;
	};
}

static int moved(GCMouse *mouse)
{
	int before = moves;
	mouse.mouseInput.mouseMovedHandler(mouse.mouseInput, 3, 4);
	return moves - before;
}

static int delivered(WineApplication *app, NSUInteger type)
{
	TestEvent *event = [[TestEvent alloc] init];
	event.type = type;
	int before = app.delivered;
	[app sendEvent:event];
	[event release];
	return app.delivered - before;
}

int main(void)
{
	@autoreleasepool {
		WineApplication *app = [[WineApplication alloc] init];
		static const NSUInteger blocked[] = {
			event_left_down, event_left_up, event_right_down, event_right_up,
			event_mouse_moved, event_left_dragged, event_right_dragged,
			event_key_down, event_key_up, event_flags_changed, event_scroll_wheel,
			event_other_down, event_other_up, event_other_dragged,
		};
		// ApplicationDefined, SystemDefined, AppKitDefined
		static const NSUInteger passed[] = { 15, 14, 13 };

		GCMouse *first = new_mouse(), *second = new_mouse();
		mice = @[ first ];
		listen_to(first);

		CHECK(delivered(app, event_mouse_moved) == 1, "input is sent to the game when the overlay is not open");

		np_overlay_shim_set_active(1);
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
		listen_to(second);
		CHECK(moved(first) == 0, "raw mouse input is not sent to the game when the overlay is open");
		CHECK(moved(second) == 0, "nor is a mouse connected while it is open");
		for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); i++)
			CHECK(delivered(app, blocked[i]) == 0, "event type %lu is not sent to the game when the overlay is open",
			      (unsigned long)blocked[i]);
		for (size_t i = 0; i < sizeof(passed) / sizeof(*passed); i++)
			CHECK(delivered(app, passed[i]) == 1, "event type %lu is still sent to the game when the overlay is open",
			      (unsigned long)passed[i]);
		[app sendEvent:nil];

		np_overlay_shim_set_active(0);
		for (size_t i = 0; i < sizeof(blocked) / sizeof(*blocked); i++)
			CHECK(delivered(app, blocked[i]) == 1, "event type %lu is sent to the game again after the overlay closes",
			      (unsigned long)blocked[i]);
		CHECK(moved(first) == 1 && moved(second) == 1, "raw mouse input is sent to the game again after the overlay closes");
		second.mouseInput.mouseMovedHandler = nil;
		CHECK(second.mouseInput.mouseMovedHandler == nil, "a handler can still be removed");
		[first release];
		[second release];
		[app release];
	}
	printf("input is blocked while the overlay is open and comes back when it closes\n");
	return 0;
}
