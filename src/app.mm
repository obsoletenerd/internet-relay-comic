// app.mm — Phase 3: AppKit shell + IRC client (Network.framework).
// Talks to the engine only through render.h (a C interface) so the shim's
// Win32 typedefs never meet ObjC's (BOOL collides).
#import <Cocoa/Cocoa.h>
#import <Network/Network.h>
#import <Security/Security.h>
#include "render.h"

// --- Keychain (generic password, service "IRComic", account "server|nick") ---
static NSDictionary *kcQueryService(NSString *service, NSString *acct) {
    return @{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
             (__bridge id)kSecAttrService: service,
             (__bridge id)kSecAttrAccount: acct};
}
static NSDictionary *kcQuery(NSString *acct) { return kcQueryService(@"IRComic", acct); }
static NSString *kcGetService(NSString *service, NSString *acct) {
    NSMutableDictionary *q = [kcQueryService(service, acct) mutableCopy];
    q[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef out = NULL;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)q, &out) != errSecSuccess) return nil;
    return [[NSString alloc] initWithData:CFBridgingRelease(out) encoding:NSUTF8StringEncoding];
}
static NSString *kcGet(NSString *acct) {
    NSString *p = kcGetService(@"IRComic", acct);
    return p ?: kcGetService(@"MacomicChat", acct);   // migrate pre-rename passwords
}
static void kcSet(NSString *acct, NSString *pass) {
    SecItemDelete((__bridge CFDictionaryRef)kcQuery(acct));
    if (!pass.length) return;
    NSMutableDictionary *q = [kcQuery(acct) mutableCopy];
    q[(__bridge id)kSecValueData] = [pass dataUsingEncoding:NSUTF8StringEncoding];
    SecItemAdd((__bridge CFDictionaryRef)q, NULL);
}

@interface ComicPageView : NSView
@property (strong) NSArray<NSString *> *tipSig;    // rect|url signature of current tooltips
@property (strong) NSArray<NSString *> *tipURLs;   // retains tooltip owners
@end
@implementation ComicPageView
- (BOOL)isFlipped { return YES; }

- (NSString *)linkAt:(NSPoint)p {
    for (int i = 0; i < CCLinkCount(); i++)
        if (NSPointInRect(p, NSRectFromCGRect(CCLinkRect(i))))
            return [NSString stringWithUTF8String:CCLinkURL(i)];
    return nil;
}

- (void)mouseDown:(NSEvent *)e {
    NSString *url = [self linkAt:[self convertPoint:e.locationInWindow fromView:nil]];
    if (url) [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:url]];
    else [super mouseDown:e];
}

- (NSMenu *)menuForEvent:(NSEvent *)e {
    NSString *url = [self linkAt:[self convertPoint:e.locationInWindow fromView:nil]];
    if (!url) return nil;
    NSMenu *m = [[NSMenu alloc] init];
    NSMenuItem *open = [m addItemWithTitle:@"Open Link" action:@selector(openLink:) keyEquivalent:@""];
    open.target = self; open.representedObject = url;
    NSMenuItem *copy = [m addItemWithTitle:@"Copy Link" action:@selector(copyLink:) keyEquivalent:@""];
    copy.target = self; copy.representedObject = url;
    return m;
}
- (void)openLink:(NSMenuItem *)it {
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:it.representedObject]];
}
- (void)copyLink:(NSMenuItem *)it {
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:it.representedObject forType:NSPasteboardTypeString];
}

- (void)resetCursorRects {
    for (int i = 0; i < CCLinkCount(); i++)
        [self addCursorRect:NSRectFromCGRect(CCLinkRect(i)) cursor:NSCursor.pointingHandCursor];
}

// Hover tooltips show the real URL behind [www]/image bubbles. Links are only
// known after a render, so refresh from drawRect when they change.
- (void)refreshLinkWidgets {
    NSMutableArray *urls = [NSMutableArray array];
    for (int i = 0; i < CCLinkCount(); i++)
        [urls addObject:[NSString stringWithFormat:@"%@|%@", NSStringFromRect(NSRectFromCGRect(CCLinkRect(i))),
                         [NSString stringWithUTF8String:CCLinkURL(i)]]];
    if ([urls isEqualToArray:self.tipSig]) return;
    self.tipSig = urls;
    [self removeAllToolTips];
    NSMutableArray *owners = [NSMutableArray array];
    for (int i = 0; i < CCLinkCount(); i++) {
        NSString *u = [NSString stringWithUTF8String:CCLinkURL(i)];
        [owners addObject:u];   // tooltip owners aren't retained by AppKit
        [self addToolTipRect:NSRectFromCGRect(CCLinkRect(i)) owner:u userData:NULL];
    }
    self.tipURLs = owners;
    [self.window invalidateCursorRectsForView:self];
}
- (void)relayout {
    NSScrollView *sv = self.enclosingScrollView;
    // pin to bottom if we were there (chat view behavior), incl. across reflows
    BOOL atBottom = !sv || NSMaxY(sv.contentView.bounds) >= NSMaxY(self.frame) - 4;
    if (sv) CCSetViewWidth(sv.contentView.bounds.size.width);
    NSSize sz = NSSizeFromCGSize(CCPageSize());
    if (sv) sz.height = MAX(sz.height, sv.contentView.bounds.size.height); // fill below the frames
    [self setFrameSize:sz];
    if (atBottom) [self scrollPoint:NSMakePoint(0, NSMaxY(self.frame))];
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)dirty {
    CGContextRef ctx = [NSGraphicsContext currentContext].CGContext;
    CGContextSetRGBFillColor(ctx, 0.93, 0.93, 0.93, 1);
    CGContextFillRect(ctx, NSRectToCGRect(self.bounds));
    CCSetVisibleRect(NSRectToCGRect(self.visibleRect));
    CCRenderPage(ctx);
    [self refreshLinkWidgets];
}
@end

// ---------------------------------------------------------------------------
// IRCClient — client sufficient for daily Libera.chat use: TLS (6697),
// CAP negotiation + SASL PLAIN (identify-before-join), NickServ fallback,
// NICK/USER registration, PING/PONG + keepalive/timeout, 433 retry, JOIN,
// PRIVMSG/NOTICE, CTCP ACTION, echo-message.
// All callbacks fire on the main queue.
// ---------------------------------------------------------------------------
@interface IRCClient : NSObject
@property (copy) NSString *nick, *channel, *password;       // password: SASL/NickServ
@property (assign) BOOL echoEnabled;                        // server echoes our PRIVMSGs
@property (copy) void (^onStatus)(NSString *);              // progress while connecting
@property (copy) void (^onJoined)(void);                    // our first JOIN succeeded
@property (copy) void (^onClosed)(NSString *);              // any disconnect
// nick, target (#chan or our nick), text, mode, isNotice
@property (copy) void (^onMessage)(NSString *, NSString *, NSString *, int, BOOL);
// membership traffic, forwarded raw: JOIN/PART/QUIT/KICK/NICK/353; nick, params
@property (copy) void (^onPresence)(NSString *, NSString *, NSArray<NSString *> *);
@property (copy) void (^sendHook)(NSString *);              // test seam: sees every outgoing line
- (void)ingest:(NSData *)d;   // receive path; public so --irctest can drive it
- (void)sendLine:(NSString *)line;
- (NSArray<NSString *> *)privmsg:(NSString *)target text:(NSString *)text;
@end

// mIRC formatting (bold/color/etc.) has no comic equivalent — strip it.
static NSString *StripFormatting(NSString *s) {
    NSMutableString *out = [NSMutableString stringWithCapacity:s.length];
    for (NSUInteger i = 0; i < s.length; i++) {
        unichar c = [s characterAtIndex:i];
        if (c == 3) {                          // \x03[fg[,bg]] color code
            NSUInteger j = i + 1, d = 0;
            while (j < s.length && d < 2 && isdigit([s characterAtIndex:j])) { j++; d++; }
            if (d && j < s.length && [s characterAtIndex:j] == ',') {
                NSUInteger k = j + 1, d2 = 0;
                while (k < s.length && d2 < 2 && isdigit([s characterAtIndex:k])) { k++; d2++; }
                if (d2) j = k;
            }
            i = j - 1;
        } else if (c == 2 || c == 0x1D || c == 0x1F || c == 0x1E || c == 0x11 ||
                   c == 0x16 || c == 0x0F) {
            // bold/italic/underline/strike/mono/reverse/reset
        } else
            [out appendFormat:@"%C", c];
    }
    return out;
}

@implementation IRCClient {
    nw_connection_t conn;
    NSMutableData *rxbuf;
    NSMutableSet *offeredCaps;
    BOOL joined, saslOK;
    NSTimer *pingTimer;
    NSDate *lastRx;
}

- (instancetype)init {
    if ((self = [super init])) {
        rxbuf = [NSMutableData data];
        offeredCaps = [NSMutableSet set];
        lastRx = [NSDate date];
    }
    return self;
}

- (void)connectTo:(NSString *)host port:(int)port {
    // ponytail: TLS iff port 6697 (Libera's standard); no cert options.
    nw_parameters_t params = nw_parameters_create_secure_tcp(
        port == 6697 ? NW_PARAMETERS_DEFAULT_CONFIGURATION : NW_PARAMETERS_DISABLE_PROTOCOL,
        NW_PARAMETERS_DEFAULT_CONFIGURATION);
    nw_endpoint_t ep = nw_endpoint_create_host(host.UTF8String,
        [NSString stringWithFormat:@"%d", port].UTF8String);
    conn = nw_connection_create(ep, params);
    nw_connection_set_queue(conn, dispatch_get_main_queue());
    __weak IRCClient *wself = self;
    nw_connection_set_state_changed_handler(conn, ^(nw_connection_state_t st, nw_error_t err) {
        IRCClient *s = wself; if (!s) return;
        if (st == nw_connection_state_waiting)
            s.onStatus([NSString stringWithFormat:@"Waiting for network... (%d)",
                        err ? nw_error_get_error_code(err) : 0]);
        else if (st == nw_connection_state_ready) {
            s.onStatus(@"Connected, registering nick...");
            [s sendLine:@"CAP LS 302"];   // delays welcome until CAP END
            [s sendLine:[NSString stringWithFormat:@"NICK %@", s.nick]];
            [s sendLine:[NSString stringWithFormat:@"USER %@ 0 * :%@", s.nick, s.nick]];
            [s startKeepalive];
            [s receiveLoop];
        } else if (st == nw_connection_state_failed)
            [s closed:[NSString stringWithFormat:@"Connection failed (%d)",
                       err ? nw_error_get_error_code(err) : 0]];
        else if (st == nw_connection_state_cancelled)
            [s closed:@"Disconnected"];
    });
    self.onStatus([NSString stringWithFormat:@"Connecting to %@:%d...", host, port]);
    nw_connection_start(conn);
}

- (void)close {
    if (conn) { nw_connection_cancel(conn); }
}

- (void)closed:(NSString *)why {
    [pingTimer invalidate]; pingTimer = nil;
    if (!conn) return;
    conn = nil;
    self.onClosed(why);
}

- (void)startKeepalive {
    __weak IRCClient *wself = self;
    pingTimer = [NSTimer scheduledTimerWithTimeInterval:60 repeats:YES block:^(NSTimer *t) {
        IRCClient *s = wself; if (!s) return;
        if (-[s->lastRx timeIntervalSinceNow] > 180) {   // nothing heard in 3 min
            s.onStatus(@"Ping timeout");
            [s close];
        } else
            [s sendLine:@"PING :keepalive"];
    }];
}

- (void)sendLine:(NSString *)line {
    if (self.sendHook) self.sendHook(line);
    if (!conn) return;
    NSData *d = [[line stringByAppendingString:@"\r\n"] dataUsingEncoding:NSUTF8StringEncoding];
    dispatch_data_t dd = dispatch_data_create(d.bytes, d.length, dispatch_get_main_queue(),
                                              DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    nw_connection_send(conn, dd, NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true,
                       ^(nw_error_t err) {});
}

// Send text as PRIVMSGs, split so each stays under IRC's 512-byte line cap
// (400-byte payload budget leaves room for the server-added :nick!user@host
// prefix on relay). Returns the chunks for local/echo rendering.
- (NSArray<NSString *> *)privmsg:(NSString *)target text:(NSString *)text {
    NSMutableArray *chunks = [NSMutableArray array];
    while (text.length) {
        NSUInteger n = MIN((NSUInteger)400, text.length);
        while (n > 1 && [[text substringToIndex:n]
                   lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 400)
            n--;
        if (n < text.length) {
            NSRange r = [text rangeOfComposedCharacterSequenceAtIndex:n];
            if (r.location < n) n = r.location;             // don't split an emoji
            NSRange sp = [text rangeOfString:@" " options:NSBackwardsSearch
                                       range:NSMakeRange(0, n)];
            if (sp.location != NSNotFound && sp.location > n / 2)
                n = sp.location;                            // prefer a word break
        }
        NSString *chunk = [[text substringToIndex:MAX(n, (NSUInteger)1)]
            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        text = [[text substringFromIndex:MAX(n, (NSUInteger)1)]
            stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (!chunk.length) continue;
        [chunks addObject:chunk];
        [self sendLine:[NSString stringWithFormat:@"PRIVMSG %@ :%@", target, chunk]];
    }
    return chunks;
}

- (void)receiveLoop {
    __weak IRCClient *wself = self;
    nw_connection_receive(conn, 1, 65536,
        ^(dispatch_data_t data, nw_content_context_t c, bool complete, nw_error_t err) {
            IRCClient *s = wself; if (!s || !s->conn) return;
            if (data)
                dispatch_data_apply(data, ^bool(dispatch_data_t r, size_t off, const void *buf, size_t n) {
                    [s ingest:[NSData dataWithBytes:buf length:n]]; return true;
                });
            if (err || complete) [s close];
            else [s receiveLoop];
        });
}

- (void)ingest:(NSData *)d {
    lastRx = [NSDate date];
    [rxbuf appendData:d];
    for (;;) {
        NSRange nl = [rxbuf rangeOfData:[NSData dataWithBytes:"\n" length:1]
                                options:0 range:NSMakeRange(0, rxbuf.length)];
        if (nl.location == NSNotFound) return;
        NSData *ld = [rxbuf subdataWithRange:NSMakeRange(0, nl.location)];
        [rxbuf replaceBytesInRange:NSMakeRange(0, nl.location + 1) withBytes:NULL length:0];
        NSString *line = [[NSString alloc] initWithData:ld encoding:NSUTF8StringEncoding]
                      ?: [[NSString alloc] initWithData:ld encoding:NSISOLatin1StringEncoding];
        line = [line stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"\r"]];
        if (line.length) [self handleLine:line];
    }
}

- (void)handleLine:(NSString *)line {
    NSString *prefix = @"", *trailing = nil;
    if ([line hasPrefix:@"@"]) {   // IRCv3 message tags — strip (nothing uses them yet)
        NSRange sp = [line rangeOfString:@" "];
        if (sp.location == NSNotFound) return;
        line = [line substringFromIndex:sp.location + 1];
    }
    if ([line hasPrefix:@":"]) {
        NSRange sp = [line rangeOfString:@" "];
        if (sp.location == NSNotFound) return;
        prefix = [line substringWithRange:NSMakeRange(1, sp.location - 1)];
        line = [line substringFromIndex:sp.location + 1];
    }
    NSRange tr = [line rangeOfString:@" :"];
    if (tr.location != NSNotFound) {
        trailing = [line substringFromIndex:tr.location + 2];
        line = [line substringToIndex:tr.location];
    }
    NSMutableArray<NSString *> *params = [[line componentsSeparatedByString:@" "] mutableCopy];
    [params removeObject:@""];
    if (!params.count) return;
    NSString *cmd = [params[0] uppercaseString];
    [params removeObjectAtIndex:0];
    if (trailing) [params addObject:trailing];
    NSString *fromNick = [prefix componentsSeparatedByString:@"!"][0];

    if ([cmd isEqualToString:@"PING"]) {
        [self sendLine:[NSString stringWithFormat:@"PONG :%@", params.lastObject ?: @""]];
    } else if ([cmd isEqualToString:@"CAP"]) {
        NSString *sub = params.count > 1 ? params[1] : @"";
        NSString *caps = params.lastObject ?: @"";
        if ([sub isEqualToString:@"LS"]) {
            for (NSString *c in [caps componentsSeparatedByString:@" "])
                if (c.length) [offeredCaps addObject:[c componentsSeparatedByString:@"="][0]];
            if (params.count >= 3 && [params[2] isEqualToString:@"*"]) return;  // more LS lines coming
            NSMutableArray *want = [NSMutableArray array];
            for (NSString *c in @[@"sasl", @"server-time", @"echo-message", @"multi-prefix", @"away-notify"])
                if ([offeredCaps containsObject:c]) [want addObject:c];
            if (want.count)
                [self sendLine:[@"CAP REQ :" stringByAppendingString:[want componentsJoinedByString:@" "]]];
            else
                [self sendLine:@"CAP END"];
        } else if ([sub isEqualToString:@"ACK"]) {
            if ([caps containsString:@"echo-message"]) self.echoEnabled = YES;
            if ([caps containsString:@"sasl"] && self.password.length) {
                self.onStatus(@"Authenticating (SASL)...");
                [self sendLine:@"AUTHENTICATE PLAIN"];
            } else
                [self sendLine:@"CAP END"];
        } else if ([sub isEqualToString:@"NAK"]) {
            [self sendLine:@"CAP END"];
        }
    } else if ([cmd isEqualToString:@"AUTHENTICATE"]) {
        if (![params.firstObject isEqualToString:@"+"]) return;
        NSMutableData *blob = [NSMutableData data];   // authzid \0 authcid \0 password
        [blob appendData:[self.nick dataUsingEncoding:NSUTF8StringEncoding]];
        [blob appendBytes:"\0" length:1];
        [blob appendData:[self.nick dataUsingEncoding:NSUTF8StringEncoding]];
        [blob appendBytes:"\0" length:1];
        [blob appendData:[self.password dataUsingEncoding:NSUTF8StringEncoding]];
        [self sendLine:[@"AUTHENTICATE " stringByAppendingString:
                        [blob base64EncodedStringWithOptions:0]]];
    } else if ([cmd isEqualToString:@"903"]) {        // SASL success
        saslOK = YES;
        self.onStatus(@"SASL authentication successful");
        [self sendLine:@"CAP END"];
    } else if ([cmd isEqualToString:@"904"] || [cmd isEqualToString:@"905"] ||
               [cmd isEqualToString:@"906"] || [cmd isEqualToString:@"908"]) {
        self.onStatus([NSString stringWithFormat:@"SASL failed (%@) — continuing unauthenticated",
                       params.lastObject ?: cmd]);
        [self sendLine:@"CAP END"];
    } else if ([cmd isEqualToString:@"001"]) {
        if (self.password.length && !saslOK) {        // SASL-less network: NickServ fallback
            self.onStatus(@"Identifying with NickServ...");
            [self sendLine:[NSString stringWithFormat:@"PRIVMSG NickServ :IDENTIFY %@", self.password]];
        }
        self.onStatus(@"Registered, joining channel...");
        [self sendLine:[NSString stringWithFormat:@"JOIN %@", self.channel]];
    } else if ([cmd isEqualToString:@"433"]) {   // nick in use
        self.nick = [self.nick stringByAppendingString:@"_"];
        self.onStatus([NSString stringWithFormat:@"Nick in use, trying %@...", self.nick]);
        [self sendLine:[NSString stringWithFormat:@"NICK %@", self.nick]];
    } else if ([@[@"JOIN", @"PART", @"QUIT", @"KICK", @"NICK", @"353"] containsObject:cmd]) {
        if ([cmd isEqualToString:@"NICK"] && [fromNick isEqualToString:self.nick])
            self.nick = params.lastObject;
        if (self.onPresence) self.onPresence(cmd, fromNick, params);
        if ([cmd isEqualToString:@"JOIN"] && [fromNick isEqualToString:self.nick] && !joined) {
            joined = YES;
            self.onJoined();
        }
    } else if ([cmd isEqualToString:@"ERROR"]) {
        [self close];
        self.onStatus(params.lastObject ?: @"Server error");
    } else if ([cmd isEqualToString:@"PRIVMSG"] || [cmd isEqualToString:@"NOTICE"]) {
        if (params.count < 2 || !fromNick.length || [fromNick containsString:@"."]) {
            // server notices → connection status while joining, else drop
            if (!joined && params.lastObject) self.onStatus(params.lastObject);
            return;
        }
        NSString *text = params.lastObject;
        BOOL isNotice = [cmd isEqualToString:@"NOTICE"];
        int mode = 0;
        if ([text hasPrefix:@"\x01" @"ACTION "]) {   // CTCP ACTION
            text = [[text substringFromIndex:8]
                stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"\x01"]];
            mode = 3;
        } else if (isNotice || [params[0] isEqualToString:self.nick]) {
            mode = 2;   // private messages & notices (NickServ etc.) render as whisper
        } else if ([text hasPrefix:@"\x01"]) {
            return;     // ponytail: other CTCP (VERSION etc.) ignored
        }
        self.onMessage(fromNick, params[0], StripFormatting(text), mode, isNotice);
    } else if (!joined && [cmd intValue] && params.count && params.lastObject.length > 3) {
        self.onStatus(params.lastObject);   // surface numerics (MOTD etc.) as status
    }
}
@end

// ---------------------------------------------------------------------------
// EmotionWheelView — the classic Comic Chat control: click/drag around the
// wheel to pick an emotion, distance from center = intensity, center = neutral
// (automatic inference from text). Order matches the engine's EM_* angles.
// ---------------------------------------------------------------------------
static NSString *const kEmotionEmoji[8] = { @"🙂", @"😏", @"🥱", @"😨", @"🙁", @"😠", @"😤", @"😆" };
static NSString *const kEmotionName[8]  = { @"happy", @"coy", @"bored", @"scared",
                                            @"sad", @"angry", @"shout", @"laugh" };

@interface EmotionWheelView : NSView
@property (copy) void (^onEmotion)(double emotion, double intensity, NSString *label);
@property (assign) NSPoint sel;       // current pick, view coords (center = auto)
@end
@implementation EmotionWheelView

- (void)drawRect:(NSRect)dirty {
    NSPoint c = NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));
    CGFloat R = MIN(self.bounds.size.width, self.bounds.size.height) / 2 - 4;
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill(self.bounds);
    NSBezierPath *ring = [NSBezierPath bezierPathWithOvalInRect:
        NSMakeRect(c.x - R, c.y - R, 2 * R, 2 * R)];
    [[NSColor controlBackgroundColor] setFill]; [ring fill];
    [[NSColor separatorColor] setStroke]; [ring stroke];
    NSDictionary *attrs = @{NSFontAttributeName: [NSFont systemFontOfSize:16]};
    for (int k = 0; k < 8; k++) {
        double a = k * M_PI / 4;
        NSPoint p = NSMakePoint(c.x + cos(a) * R * 0.72, c.y + sin(a) * R * 0.72);
        NSSize sz = [kEmotionEmoji[k] sizeWithAttributes:attrs];
        [kEmotionEmoji[k] drawAtPoint:NSMakePoint(p.x - sz.width / 2, p.y - sz.height / 2)
                       withAttributes:attrs];
    }
    NSString *mid = @"😐";
    NSSize msz = [mid sizeWithAttributes:attrs];
    [mid drawAtPoint:NSMakePoint(c.x - msz.width / 2, c.y - msz.height / 2) withAttributes:attrs];
    if (!NSEqualPoints(self.sel, NSZeroPoint)) {
        [[NSColor controlAccentColor] setFill];
        [[NSBezierPath bezierPathWithOvalInRect:
            NSMakeRect(self.sel.x - 4, self.sel.y - 4, 8, 8)] fill];
    }
}

- (void)pick:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    NSPoint c = NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));
    CGFloat R = MIN(self.bounds.size.width, self.bounds.size.height) / 2 - 4;
    double dx = p.x - c.x, dy = p.y - c.y, r = hypot(dx, dy);
    if (r > R) return;
    double intensity = r / (R * 0.85);
    if (intensity < 0.2) {
        self.sel = NSZeroPoint;
        if (self.onEmotion) self.onEmotion(0, -1, @"auto");
    } else {
        int k = ((int)lround(atan2(dy, dx) / (M_PI / 4)) % 8 + 8) % 8;
        self.sel = p;
        if (self.onEmotion)
            self.onEmotion(k * M_PI / 4, MIN(intensity, 1.0), kEmotionName[k]);
    }
    self.needsDisplay = YES;
}
- (void)mouseDown:(NSEvent *)e { [self pick:e]; }
- (void)mouseDragged:(NSEvent *)e { [self pick:e]; }
@end

// ---------------------------------------------------------------------------
// TabBarView — room tabs with a per-tab close button (NSSegmentedControl can't
// host one). Titles come pre-decorated (unread dot) from the delegate.
// ---------------------------------------------------------------------------
@interface TabBarView : NSView
@property (strong) NSArray<NSString *> *titles;
@property (assign) NSInteger selected;
@property (copy) void (^onSelect)(NSInteger);
@property (copy) void (^onClose)(NSInteger);
@end
@implementation TabBarView {
    NSMutableArray<NSValue *> *tabRects;   // frame per tab, rebuilt on draw
}

static const CGFloat kTabPad = 10, kTabGap = 4, kTabMaxW = 170, kCloseW = 16;

- (void)drawRect:(NSRect)dirty {
    if (!tabRects) tabRects = [NSMutableArray array];
    [tabRects removeAllObjects];
    NSDictionary *attrs = @{NSFontAttributeName: [NSFont systemFontOfSize:12],
                            NSForegroundColorAttributeName: NSColor.labelColor};
    CGFloat x = 0, h = self.bounds.size.height;
    for (NSInteger i = 0; i < (NSInteger)self.titles.count; i++) {
        NSString *t = self.titles[i];
        CGFloat tw = MIN([t sizeWithAttributes:attrs].width, kTabMaxW);
        NSRect tab = NSMakeRect(x, 1, tw + 2 * kTabPad + kCloseW, h - 2);
        [tabRects addObject:[NSValue valueWithRect:tab]];
        NSBezierPath *bp = [NSBezierPath bezierPathWithRoundedRect:tab xRadius:5 yRadius:5];
        [(i == self.selected ? NSColor.controlAccentColor
                             : NSColor.controlBackgroundColor) setFill];
        [bp fill];
        NSDictionary *ta = (i == self.selected)
            ? @{NSFontAttributeName: [NSFont systemFontOfSize:12],
                NSForegroundColorAttributeName: NSColor.alternateSelectedControlTextColor}
            : attrs;
        [t drawInRect:NSMakeRect(tab.origin.x + kTabPad, tab.origin.y + (tab.size.height - 16) / 2,
                                 tw, 16) withAttributes:ta];
        NSString *xMark = @"✕";
        [xMark drawInRect:NSMakeRect(NSMaxX(tab) - kCloseW - 4,
                                     tab.origin.y + (tab.size.height - 15) / 2, kCloseW, 15)
           withAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:9],
                            NSForegroundColorAttributeName:
                                (i == self.selected ? NSColor.alternateSelectedControlTextColor
                                                    : NSColor.secondaryLabelColor)}];
        x = NSMaxX(tab) + kTabGap;
    }
}

- (void)mouseDown:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    for (NSInteger i = 0; i < (NSInteger)tabRects.count; i++) {
        NSRect tab = tabRects[i].rectValue;
        if (!NSPointInRect(p, tab)) continue;
        if (p.x >= NSMaxX(tab) - kCloseW - 6) {
            if (self.onClose) self.onClose(i);
        } else if (self.onSelect) {
            self.onSelect(i);
        }
        return;
    }
}
@end

// One tab: a channel or a private query, with its own comic page.
@interface Room : NSObject
@property (copy) NSString *name;                        // "#chan" or a nick
@property (assign) BOOL isChannel, unread;
@property (assign) int backdrop;                        // 0 = white; 1.. = CCBackdropName
@property (assign) void *page;                          // CUnitPanelPage*
@property (strong) NSMutableArray<NSString *> *members; // possibly @/+ prefixed
@property (copy) NSString *lastEvent;
@end
@implementation Room
@end

static NSString *BareNick(NSString *n) {   // strip @+%&~ status prefixes
    NSUInteger i = 0;
    while (i < n.length &&
           [@"@+%&~" rangeOfString:[n substringWithRange:NSMakeRange(i, 1)]].location != NSNotFound)
        i++;
    return [n substringFromIndex:i];
}

@interface AppDelegate : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property (assign) int castCount;
@property (strong) NSWindow *window;
@property (strong) ComicPageView *pageView;
@property (strong) NSScrollView *scroll;
@property (strong) IRCClient *irc;
// connect sheet (fields live in the sheet; the offline bar has one button)
@property (strong) NSWindow *sheet;
@property (strong) NSTextField *serverField, *portField, *nickField, *channelField;
@property (strong) NSSecureTextField *passField;
@property (strong) NSMutableArray<NSButton *> *charButtons;
@property (assign) NSInteger selfCast;
@property (strong) NSButton *autoBox, *connectBtn;
// reconnect
@property (strong) NSTimer *reconnectTimer;
@property (assign) int reconnectDelay;
@property (assign) BOOL sessionUp, userQuit;
@property (strong) NSMutableDictionary *pendingModes;  // sent text → mode, for echo-message
// status bar
@property (strong) NSTextField *statusLabel;
@property (strong) NSButton *cancelBtn;
// compose bar
@property (strong) NSTextField *field;
@property (strong) NSPopUpButton *modePopup, *backdropPopup;
@property (strong) EmotionWheelView *wheel;
// rooms
@property (strong) NSMutableArray<Room *> *rooms;
@property (strong) Room *currentRoom;
@property (assign) void *lobbyPage;   // the pre-connect page (welcome strip)
@property (strong) TabBarView *tabBar;
@property (strong) NSScrollView *memberScroll;
@property (strong) NSTableView *memberTable;
@property (strong) NSTextField *eventLabel;
@property (assign) int mentions;
@end

@implementation AppDelegate

- (NSTextField *)barField:(NSString *)placeholder x:(CGFloat)x w:(CGFloat)w {
    NSTextField *f = [[NSTextField alloc] initWithFrame:NSMakeRect(x, 5, w, 24)];
    f.placeholderString = placeholder;
    f.autoresizingMask = NSViewMaxYMargin;
    [self.window.contentView addSubview:f];
    return f;
}

// Easter egg: a different welcome strip every launch — random characters,
// random backdrops, random positive poses.
- (void)composeWelcome {
    int n = self.castCount, bds = CCBackdropCount();
    if (!n) return;
    int a = arc4random_uniform(n);
    int b = n > 1 ? (a + 1 + arc4random_uniform(n - 1)) % n : a;
    NSArray *hellos = @[@"Welcome to Internet Relay Comic!",
                        @"Oh hey, you found Internet Relay Comic!",
                        @"You're here! Welcome to Internet Relay Comic!",
                        @"Greetings from the comic dimension!"];
    NSArray *howtos = @[@"Click Connect… below to join an IRC server!",
                        @"Hit that Connect… button below and pick your character!",
                        @"Press Connect… down there to get chatting!"];
    NSArray *tips   = @[@"Once you're in, type /help for the commands.",
                        @"Try the emotion wheel — strike a pose!",
                        @"Post an image link and watch it land in a bubble!",
                        @"Whisper someone by picking them in the member list."];
    static const int positive[] = { 0, 1, 7 };   // happy, coy, laugh
    int (^pick)(NSArray *) = ^(NSArray *arr) { return (int)arc4random_uniform((u_int32_t)arr.count); };
    void (^say)(int, NSString *) = ^(int who, NSString *line) {
        if (bds) CCSetBackdrop(1 + arc4random_uniform(bds));
        CCSetEmotion(who, positive[arc4random_uniform(3)] * M_PI / 4,
                     0.4 + arc4random_uniform(60) / 100.0);
        CCSay(who, line.UTF8String, 0);
    };
    say(a, hellos[pick(hellos)]);
    say(b, howtos[pick(howtos)]);
    say(arc4random_uniform(2) ? a : b, tips[pick(tips)]);
    CCSetBackdrop(0);
}

// --- connect sheet -------------------------------------------------------

- (NSTextField *)sheetField:(NSString *)ph frame:(NSRect)r in:(NSView *)v secure:(BOOL)secure {
    NSTextField *f = secure ? [[NSSecureTextField alloc] initWithFrame:r]
                            : [[NSTextField alloc] initWithFrame:r];
    f.placeholderString = ph;
    [v addSubview:f];
    return f;
}

- (void)sheetLabel:(NSString *)t at:(NSPoint)p in:(NSView *)v {
    NSTextField *l = [[NSTextField alloc] initWithFrame:NSMakeRect(p.x, p.y, 78, 17)];
    l.editable = NO;
    l.bezeled = NO;
    l.drawsBackground = NO;
    l.font = [NSFont systemFontOfSize:12];
    l.textColor = NSColor.secondaryLabelColor;
    l.stringValue = t;
    [v addSubview:l];
}

- (void)buildSheet {
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    self.sheet = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 568, 468)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    self.sheet.title = @"Connect to IRC";
    NSView *v = self.sheet.contentView;

    [self sheetLabel:@"Server" at:NSMakePoint(20, 431) in:v];
    self.serverField = [self sheetField:@"irc.libera.chat" frame:NSMakeRect(100, 428, 280, 24) in:v secure:NO];
    [self sheetLabel:@"Port" at:NSMakePoint(396, 431) in:v];
    self.portField = [self sheetField:@"6697" frame:NSMakeRect(436, 428, 60, 24) in:v secure:NO];
    [self sheetLabel:@"Nickname" at:NSMakePoint(20, 396) in:v];
    self.nickField = [self sheetField:@"Nickname" frame:NSMakeRect(100, 393, 140, 24) in:v secure:NO];
    [self sheetLabel:@"Password" at:NSMakePoint(256, 396) in:v];
    self.passField = (NSSecureTextField *)[self sheetField:@"Optional"
        frame:NSMakeRect(336, 393, 160, 24) in:v secure:YES];
    self.passField.toolTip = @"NickServ/SASL password (stored in the Keychain); optional";
    [self sheetLabel:@"Channel" at:NSMakePoint(20, 361) in:v];
    self.channelField = [self sheetField:@"#channel" frame:NSMakeRect(100, 358, 140, 24) in:v secure:NO];
    self.autoBox = [[NSButton alloc] initWithFrame:NSMakeRect(336, 359, 160, 22)];
    [self.autoBox setButtonType:NSButtonTypeSwitch];
    self.autoBox.title = @"Autoconnect at launch";
    [v addSubview:self.autoBox];

    [self sheetLabel:@"Character" at:NSMakePoint(20, 326) in:v];
    NSScrollView *grid = [[NSScrollView alloc] initWithFrame:NSMakeRect(20, 52, 528, 268)];
    grid.hasVerticalScroller = YES;
    grid.borderType = NSBezelBorder;
    const int cols = 5;
    const CGFloat cw = 100, ch = 104;
    int rows = (self.castCount + cols - 1) / cols;
    NSView *gv = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, cols * cw + 8, rows * ch + 8)];
    self.charButtons = [NSMutableArray array];
    for (int i = 0; i < self.castCount; i++) {
        int row = i / cols, col = i % cols;
        NSButton *b = [[NSButton alloc] initWithFrame:
            NSMakeRect(4 + col * cw, gv.frame.size.height - ch * (row + 1) - 4, cw - 4, ch - 4)];
        [b setButtonType:NSButtonTypePushOnPushOff];
        b.bezelStyle = NSBezelStyleRegularSquare;
        b.imagePosition = NSImageAbove;
        b.title = [NSString stringWithUTF8String:CCCastName(i)];
        b.font = [NSFont systemFontOfSize:11];
        CGImageRef icon = CCCastIcon(i);
        if (icon) {
            NSImage *im = [[NSImage alloc] initWithCGImage:icon size:NSMakeSize(64, 64)];
            b.image = im;
        }
        b.tag = i;
        b.target = self;
        b.action = @selector(charPicked:);
        [gv addSubview:b];
        [self.charButtons addObject:b];
    }
    grid.documentView = gv;
    [v addSubview:grid];

    NSButton *cancel = [[NSButton alloc] initWithFrame:NSMakeRect(368, 12, 90, 30)];
    cancel.title = @"Cancel";
    cancel.bezelStyle = NSBezelStyleRounded;
    cancel.keyEquivalent = @"\x1b";
    cancel.target = self;
    cancel.action = @selector(sheetCancel:);
    [v addSubview:cancel];
    NSButton *go = [[NSButton alloc] initWithFrame:NSMakeRect(462, 12, 90, 30)];
    go.title = @"Connect";
    go.bezelStyle = NSBezelStyleRounded;
    go.keyEquivalent = @"\r";
    go.target = self;
    go.action = @selector(sheetConnect:);
    [v addSubview:go];

    // restore saved settings
    self.serverField.stringValue  = [ud stringForKey:@"server"]  ?: @"irc.libera.chat";
    self.portField.stringValue    = [ud stringForKey:@"port"]    ?: @"6697";
    self.nickField.stringValue    = [ud stringForKey:@"nick"]    ?: @"";
    self.channelField.stringValue = [ud stringForKey:@"channel"] ?: @"";
    self.autoBox.state = [ud boolForKey:@"autoconnect"] ? NSControlStateValueOn : NSControlStateValueOff;
    self.passField.stringValue = kcGet([NSString stringWithFormat:@"%@|%@",
        self.serverField.stringValue, self.nickField.stringValue]) ?: @"";
    self.selfCast = 0;
    NSString *savedChar = [ud stringForKey:@"character"];
    for (int i = 0; savedChar && i < self.castCount; i++)
        if ([savedChar isEqualToString:[NSString stringWithUTF8String:CCCastName(i)]])
            self.selfCast = i;
    [self charPicked:nil];
}

- (void)charPicked:(NSButton *)sender {
    if (sender) self.selfCast = sender.tag;
    for (NSButton *b in self.charButtons)
        b.state = (b.tag == self.selfCast) ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)openSheet:(id)sender {
    [self.window beginSheet:self.sheet completionHandler:nil];
    [self.sheet makeFirstResponder:self.nickField.stringValue.length ? nil : self.nickField];
}

- (void)sheetCancel:(id)sender {
    [self.window endSheet:self.sheet];
}

- (void)sheetConnect:(id)sender {
    if (!self.serverField.stringValue.length || !self.nickField.stringValue.length ||
        !self.channelField.stringValue.length) {
        NSBeep();
        return;
    }
    [self.window endSheet:self.sheet];
    [self connect:nil];
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    CGSize psz = CCPageSize();
    NSRect frame = NSMakeRect(0, 0, MAX(psz.width + 16, 760), 700);
    self.window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"Internet Relay Comic";
    NSView *content = self.window.contentView;

    const CGFloat barH = 34;
    self.scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, barH, frame.size.width, frame.size.height - barH)];
    self.scroll.hasVerticalScroller = YES;
    self.scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.pageView = [[ComicPageView alloc] initWithFrame:NSMakeRect(0, 0, psz.width, psz.height)];
    self.scroll.documentView = self.pageView;
    [content addSubview:self.scroll];
    [[NSNotificationCenter defaultCenter] addObserverForName:NSViewFrameDidChangeNotification
        object:self.scroll.contentView queue:nil usingBlock:^(NSNotification *n) {
            [self.pageView relayout];
        }];
    self.window.contentMinSize = NSMakeSize(740, 400);   // connect bar's natural width

    // --- chat chrome: room tabs, member list, event strip (hidden until joined) ---
    self.rooms = [NSMutableArray array];
    self.lobbyPage = CCCurrentPage();
    self.tabBar = [[TabBarView alloc] initWithFrame:NSZeroRect];
    self.tabBar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    __weak AppDelegate *wtab = self;
    self.tabBar.onSelect = ^(NSInteger i) {
        if (i < (NSInteger)wtab.rooms.count) [wtab switchToRoom:wtab.rooms[i]];
    };
    self.tabBar.onClose = ^(NSInteger i) { [wtab closeRoomAtIndex:i]; };
    [content addSubview:self.tabBar];
    self.memberTable = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 140, 100)];
    [self.memberTable addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"nick"]];
    self.memberTable.headerView = nil;
    self.memberTable.dataSource = self;
    self.memberTable.delegate = self;
    self.memberTable.target = self;
    self.memberTable.doubleAction = @selector(openQuery:);
    self.memberScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    self.memberScroll.hasVerticalScroller = YES;
    self.memberScroll.autoresizingMask = NSViewMinXMargin | NSViewHeightSizable;
    self.memberScroll.documentView = self.memberTable;
    [content addSubview:self.memberScroll];
    self.eventLabel = [[NSTextField alloc] initWithFrame:NSZeroRect];
    self.eventLabel.editable = NO;
    self.eventLabel.bezeled = NO;
    self.eventLabel.drawsBackground = NO;
    self.eventLabel.font = [NSFont systemFontOfSize:11];
    self.eventLabel.textColor = NSColor.secondaryLabelColor;
    self.eventLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.eventLabel.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    [content addSubview:self.eventLabel];
    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidBecomeKeyNotification
        object:self.window queue:nil usingBlock:^(NSNotification *n) {
            self.mentions = 0;
            NSApp.dockTile.badgeLabel = nil;
        }];

    // --- offline bar: setup lives in the connect sheet ---
    self.connectBtn = [[NSButton alloc] initWithFrame:NSMakeRect(frame.size.width - 122, 3, 114, 28)];
    self.connectBtn.title = @"Connect…";
    self.connectBtn.bezelStyle = NSBezelStyleRounded;
    self.connectBtn.keyEquivalent = @"\r";
    self.connectBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    self.connectBtn.target = self;
    self.connectBtn.action = @selector(openSheet:);
    [content addSubview:self.connectBtn];
    [self buildSheet];

    // --- status bar ---
    self.statusLabel = [self barField:@"" x:4 w:frame.size.width - 106];
    self.statusLabel.editable = NO; self.statusLabel.bezeled = NO;
    self.statusLabel.drawsBackground = NO; self.statusLabel.frameOrigin = NSMakePoint(8, 8);
    self.statusLabel.autoresizingMask |= NSViewWidthSizable;
    self.cancelBtn = [[NSButton alloc] initWithFrame:NSMakeRect(frame.size.width - 94, 3, 90, 28)];
    self.cancelBtn.title = @"Cancel";
    self.cancelBtn.bezelStyle = NSBezelStyleRounded;
    self.cancelBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    self.cancelBtn.target = self; self.cancelBtn.action = @selector(cancelConnect:);

    // --- compose bar ---
    self.modePopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(4, 4, 92, 26) pullsDown:NO];
    [self.modePopup addItemsWithTitles:@[@"Say", @"Think", @"Whisper", @"Action"]];
    self.backdropPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(100, 4, 118, 26) pullsDown:NO];
    [self.backdropPopup addItemWithTitle:@"No backdrop"];
    for (int i = 0; i < CCBackdropCount(); i++)
        [self.backdropPopup addItemWithTitle:[NSString stringWithUTF8String:CCBackdropName(i)]];
    self.backdropPopup.target = self;
    self.backdropPopup.action = @selector(backdropChanged:);
    self.field = [[NSTextField alloc] initWithFrame:NSMakeRect(222, 5, frame.size.width - 226, 24)];
    self.field.autoresizingMask = NSViewWidthSizable;
    self.field.target = self;
    self.field.action = @selector(send:);
    self.field.placeholderString = @"Type a message and press return";

    self.wheel = [[EmotionWheelView alloc] initWithFrame:NSZeroRect];
    __weak AppDelegate *wsel = self;
    self.wheel.onEmotion = ^(double em, double intensity, NSString *label) {
        CCSetEmotion((int)wsel.selfCast, em, intensity);
        if (wsel.currentRoom)
            [wsel event:(intensity <= 0 ? @"Pose: automatic (from message text)"
                         : [NSString stringWithFormat:@"Pose: %@ %d%% for the next message",
                            label, (int)(intensity * 100)])
                   room:wsel.currentRoom];
    };
    self.wheel.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [content addSubview:self.wheel];

    for (NSView *v in @[self.cancelBtn, self.modePopup, self.backdropPopup, self.field]) {
        v.autoresizingMask |= NSViewMaxYMargin;
        [content addSubview:v];
    }

    // menu bar: File > Export; Edit menu makes ⌘C/⌘V work in the text fields
    NSMenu *main = [NSMenu new];
    NSMenu *appMenu = [NSMenu new];
    [appMenu addItemWithTitle:@"Settings…" action:@selector(openSheet:) keyEquivalent:@","];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit Internet Relay Comic" action:@selector(terminate:) keyEquivalent:@"q"];
    [main addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = appMenu;
    NSMenu *fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
    [fileMenu addItemWithTitle:@"Export Comic…" action:@selector(exportComic:) keyEquivalent:@"s"];
    [fileMenu addItemWithTitle:@"Close Tab" action:@selector(closeCurrentTab:) keyEquivalent:@"w"];
    [fileMenu addItem:[NSMenuItem separatorItem]];
    [fileMenu addItemWithTitle:@"Disconnect" action:@selector(disconnect:) keyEquivalent:@"d"];
    [main addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = fileMenu;
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [editMenu addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [main addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = editMenu;
    NSApp.mainMenu = main;

    self.statusLabel.stringValue = @"Not connected";
    [self composeWelcome];
    [self showBar:0];
    [self.pageView relayout];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (self.autoBox.state == NSControlStateValueOn && self.nickField.stringValue.length)
        [self connect:nil];
}

// bar: 0=connect form, 1=connecting status, 2=compose (+ chat chrome)
- (void)showBar:(int)bar {
    self.connectBtn.hidden = (bar != 0);
    self.statusLabel.hidden = (bar == 2);
    self.cancelBtn.hidden = (bar != 1);
    for (NSView *v in @[self.modePopup, self.backdropPopup, self.field]) v.hidden = (bar != 2);
    BOOL chat = (bar == 2);
    self.tabBar.hidden = self.memberScroll.hidden = self.eventLabel.hidden =
        self.wheel.hidden = !chat;
    const CGFloat barH = 34, tabH = chat ? 26 : 0, evH = chat ? 18 : 0, sideW = chat ? 140 : 0;
    NSSize cs = self.window.contentView.bounds.size;
    self.scroll.frame = NSMakeRect(0, barH + evH, cs.width - sideW, cs.height - barH - evH - tabH);
    self.tabBar.frame = NSMakeRect(4, cs.height - tabH + 2, cs.width - 8, 22);
    self.wheel.frame = NSMakeRect(cs.width - sideW, barH + evH, sideW, sideW);
    self.memberScroll.frame = NSMakeRect(cs.width - sideW, barH + evH + sideW, sideW,
                                         cs.height - barH - evH - tabH - sideW);
    self.eventLabel.frame = NSMakeRect(8, barH, cs.width - sideW - 12, 16);
    if (bar == 2) [self.window makeFirstResponder:self.field];
}

- (int)castForNick:(NSString *)nick {
    if ([nick isEqualToString:self.irc.nick])
        return (int)self.selfCast;
    unsigned h = 5381;   // djb2 — same idea as the original's hash-by-nick auto-assign
    for (NSUInteger i = 0; i < nick.length; i++) h = h * 33 + [nick characterAtIndex:i];
    return h % self.castCount;
}

// --- rooms ---

- (Room *)roomNamed:(NSString *)name create:(BOOL)create {
    for (Room *r in self.rooms)
        if ([r.name caseInsensitiveCompare:name] == NSOrderedSame) return r;
    if (!create) return nil;
    Room *r = [Room new];
    r.name = name;
    r.isChannel = [name hasPrefix:@"#"];
    r.page = CCNewPage();
    r.members = [NSMutableArray array];
    [self.rooms addObject:r];
    [self rebuildTabs];
    return r;
}

- (void)rebuildTabs {
    NSMutableArray *ts = [NSMutableArray array];
    for (Room *r in self.rooms)
        [ts addObject:(r.unread ? [r.name stringByAppendingString:@" •"] : r.name)];
    self.tabBar.titles = ts;
    self.tabBar.selected = self.currentRoom ? (NSInteger)[self.rooms indexOfObject:self.currentRoom] : -1;
    self.tabBar.needsDisplay = YES;
}

- (void)closeRoomAtIndex:(NSInteger)i {
    if (i < 0 || i >= (NSInteger)self.rooms.count) return;
    if (self.rooms.count == 1) { NSBeep(); return; }   // keep at least one tab
    Room *r = self.rooms[i];
    if (r.isChannel && self.irc)
        [self.irc sendLine:[@"PART " stringByAppendingString:r.name]];
    [self.rooms removeObject:r];
    if (self.currentRoom == r) [self switchToRoom:self.rooms.firstObject];
    else [self rebuildTabs];
    CCFreePage(r.page);   // safe: no longer the current page
}

- (void)closeCurrentTab:(id)sender {
    if (self.currentRoom && !self.tabBar.hidden)
        [self closeRoomAtIndex:[self.rooms indexOfObject:self.currentRoom]];
}

- (void)backdropChanged:(id)sender {
    Room *r = self.currentRoom;
    if (!r) return;
    r.backdrop = (int)self.backdropPopup.indexOfSelectedItem;   // 0 = none
    CCSetBackdrop(r.backdrop);   // future panels in this room use it
    [self event:@"Backdrop set (applies to new panels)" room:r];
}

- (void)switchToRoom:(Room *)r {
    self.currentRoom = r;
    r.unread = NO;
    CCUsePage(r.page);
    CCSetBackdrop(r.backdrop);
    [self.backdropPopup selectItemAtIndex:r.backdrop];
    [self rebuildTabs];
    [self.memberTable reloadData];
    [self updateEventLabel];
    [self.pageView relayout];
    [self.pageView scrollPoint:NSMakePoint(0, NSMaxY(self.pageView.frame))];
    [self.pageView setNeedsDisplay:YES];
}

- (void)updateEventLabel {
    Room *r = self.currentRoom;
    if (!r) { self.eventLabel.stringValue = @""; return; }
    NSString *info = r.isChannel
        ? [NSString stringWithFormat:@"%@ · %lu users", r.name, (unsigned long)r.members.count]
        : r.name;
    self.eventLabel.stringValue = r.lastEvent.length
        ? [info stringByAppendingFormat:@"    %@", r.lastEvent] : info;
}

- (void)event:(NSString *)text room:(Room *)r {
    r.lastEvent = text;
    if (r == self.currentRoom) [self updateEventLabel];
}

static BOOL IsImageURL(NSURL *u) {
    static NSSet *exts;
    if (!exts) exts = [NSSet setWithArray:@[@"png", @"jpg", @"jpeg", @"gif", @"webp"]];
    return [exts containsObject:u.pathExtension.lowercaseString];
}

// URL policy: a message that is exactly one https image URL becomes an image
// bubble (fetched, aspect-fill-cropped into the balloon, click = open in
// browser). Any other URL renders as clickable "[www]" (hover shows the real
// address). ponytail: with several URLs in one message, the first one is the
// balloon's click target.
- (NSString *)processURLs:(NSString *)text link:(NSString **)outLink fetchImage:(NSString **)outFetch {
    static NSDataDetector *det;
    if (!det) det = [NSDataDetector dataDetectorWithTypes:NSTextCheckingTypeLink error:NULL];
    NSArray<NSTextCheckingResult *> *hits =
        [det matchesInString:text options:0 range:NSMakeRange(0, text.length)];
    if (!hits.count) return text;
    *outLink = hits.firstObject.URL.absoluteString;
    NSString *trimmed = [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    id iv = [[NSUserDefaults standardUserDefaults] objectForKey:@"embedImages"];
    BOOL embed = iv ? [iv boolValue] : YES;
    if (embed && hits.count == 1 && hits.firstObject.range.length == trimmed.length &&
        IsImageURL(hits.firstObject.URL) &&
        [hits.firstObject.URL.scheme isEqualToString:@"https"]) {   // https-only fetch
        *outFetch = *outLink;
        // ponytail: filler text sizes the bubble for the image (~2 lines; shows
        // only if the download fails). Keep it short — if it overflows the
        // panel, the engine splits the leftover into filler-only balloons.
        return @"[image] . . . . . . . . . . . . . . . . . . . . . .";
    }
    NSMutableString *s = [text mutableCopy];
    for (NSTextCheckingResult *h in hits.reverseObjectEnumerator)
        [s replaceCharactersInRange:h.range withString:@"[www]"];
    return s;
}

- (void)fetchImage:(NSString *)url {
    static NSMutableSet *inflight;
    if (!inflight) inflight = [NSMutableSet set];
    if ([inflight containsObject:url]) return;
    [inflight addObject:url];
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:url]];
    req.timeoutInterval = 15;
    [[NSURLSession.sharedSession dataTaskWithRequest:req
        completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [inflight removeObject:url];
                if (!data || err || data.length > 8 * 1024 * 1024) return;  // cap 8 MB
                CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
                if (!src) return;
                CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
                CFRelease(src);
                if (!img) return;
                CCSetLinkImage(url.UTF8String, img);
                CGImageRelease(img);
                [self.pageView setNeedsDisplay:YES];
            });
        }] resume];
}

- (void)exportComic:(id)sender {
    NSSavePanel *sp = [NSSavePanel savePanel];   // .pdf extension → PDF, else PNG
    sp.nameFieldStringValue = [NSString stringWithFormat:@"%@ comic.png",
                               self.currentRoom.name ?: @"IRComic"];
    [sp beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse resp) {
        if (resp != NSModalResponseOK) return;
        BOOL pdf = [sp.URL.pathExtension.lowercaseString isEqualToString:@"pdf"];
        int ok = pdf ? CCExportPDF(sp.URL.path.UTF8String) : CCExportPNG(sp.URL.path.UTF8String);
        if (self.currentRoom)
            [self event:(ok ? [@"Exported to " stringByAppendingString:sp.URL.lastPathComponent]
                            : @"Export failed") room:self.currentRoom];
    }];
}

// Comics aren't greppable; keep a plain-text log per room in ~/Library/Logs.
- (void)log:(Room *)r nick:(NSString *)nick text:(NSString *)text mode:(int)mode {
    static NSDateFormatter *df;
    static NSString *dir;
    if (!df) {
        df = [NSDateFormatter new];
        df.dateFormat = @"yyyy-MM-dd HH:mm:ss";
        dir = [@"~/Library/Logs/IRComic" stringByExpandingTildeInPath];
        [NSFileManager.defaultManager createDirectoryAtPath:dir
            withIntermediateDirectories:YES attributes:nil error:NULL];
    }
    static const char *marks[] = { "", "(thinks) ", "(whispers) ", "* " };
    NSString *fn = [dir stringByAppendingPathComponent:
        [[r.name stringByReplacingOccurrencesOfString:@"/" withString:@"_"]
            stringByAppendingString:@".log"]];
    FILE *f = fopen(fn.fileSystemRepresentation, "a");
    if (!f) return;
    fprintf(f, "%s <%s> %s%s\n", [df stringFromDate:NSDate.date].UTF8String,
            nick.UTF8String, marks[mode & 3], text.UTF8String);
    fclose(f);
}

- (void)renderRoom:(Room *)r from:(NSString *)nick text:(NSString *)text mode:(int)mode {
    [self log:r nick:nick text:text mode:mode];
    NSString *link = nil, *fetch = nil;
    text = [self processURLs:text link:&link fetchImage:&fetch];
    CCUsePage(r.page);
    CCSetBackdrop(r.backdrop);   // new panels stamp the room's backdrop
    CCSayLink([self castForNick:nick], text.UTF8String, mode, link.UTF8String);
    if (fetch) [self fetchImage:fetch];
    if (r == self.currentRoom) {
        [self.pageView relayout];
        [self.pageView scrollPoint:NSMakePoint(0, NSMaxY(self.pageView.frame))];
    } else {
        CCUsePage(self.currentRoom.page);
        if (!r.unread) { r.unread = YES; [self rebuildTabs]; }
    }
}

// --- membership ---

- (NSInteger)memberIndex:(NSString *)nick in:(Room *)r {
    NSString *bare = BareNick(nick);
    for (NSUInteger i = 0; i < r.members.count; i++)
        if ([BareNick(r.members[i]) caseInsensitiveCompare:bare] == NSOrderedSame)
            return i;
    return -1;
}

- (BOOL)removeMember:(NSString *)nick from:(Room *)r {
    NSInteger i = [self memberIndex:nick in:r];
    if (i < 0) return NO;
    [r.members removeObjectAtIndex:i];
    [self memberChanged:r];
    return YES;
}

- (void)memberChanged:(Room *)r {
    [r.members sortUsingComparator:^(NSString *a, NSString *b) {
        return [BareNick(a) caseInsensitiveCompare:BareNick(b)];
    }];
    if (r == self.currentRoom) {
        [self.memberTable reloadData];
        [self updateEventLabel];
    }
}

- (void)presence:(NSString *)cmd nick:(NSString *)nick params:(NSArray<NSString *> *)params {
    NSString *me = self.irc.nick;
    if ([cmd isEqualToString:@"JOIN"]) {
        Room *r;
        if ([nick isEqualToString:me]) {
            r = [self roomNamed:params.firstObject create:YES];
            [r.members removeAllObjects];   // rejoin: fresh NAMES follows
            [self switchToRoom:r];
        } else if ((r = [self roomNamed:params.firstObject create:NO])) {
            [r.members addObject:nick];
            [self memberChanged:r];
            [self event:[NSString stringWithFormat:@"→ %@ joined", nick] room:r];
        }
    } else if ([cmd isEqualToString:@"PART"] || [cmd isEqualToString:@"KICK"]) {
        NSString *victim = ([cmd isEqualToString:@"KICK"] && params.count > 1) ? params[1] : nick;
        Room *r = [self roomNamed:params.firstObject create:NO];
        if (!r) return;
        if ([victim isEqualToString:me]) {
            [self.rooms removeObject:r];
            if (self.currentRoom == r && self.rooms.count)
                [self switchToRoom:self.rooms.firstObject];
            else
                [self rebuildTabs];
            CCFreePage(r.page);
        } else if ([self removeMember:victim from:r]) {
            [self event:[NSString stringWithFormat:@"← %@ left", victim] room:r];
        }
    } else if ([cmd isEqualToString:@"QUIT"]) {
        for (Room *r in self.rooms)
            if (r.isChannel && [self removeMember:nick from:r])
                [self event:[NSString stringWithFormat:@"← %@ quit", nick] room:r];
    } else if ([cmd isEqualToString:@"NICK"]) {
        NSString *newNick = params.lastObject;
        for (Room *r in self.rooms) {
            if (!r.isChannel && [r.name caseInsensitiveCompare:nick] == NSOrderedSame) {
                r.name = newNick;
                [self rebuildTabs];
            }
            if ([self removeMember:nick from:r]) {
                [r.members addObject:newNick];
                [self memberChanged:r];
                [self event:[NSString stringWithFormat:@"%@ → %@", nick, newNick] room:r];
            }
        }
    } else if ([cmd isEqualToString:@"353"]) {   // NAMES chunk
        Room *r = nil;
        for (NSString *p in params)
            if ([p hasPrefix:@"#"] && (r = [self roomNamed:p create:NO])) break;
        if (!r) return;
        for (NSString *n in [params.lastObject componentsSeparatedByString:@" "])
            if (n.length && [self memberIndex:n in:r] < 0) [r.members addObject:n];
        [self memberChanged:r];
    }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv {
    return self.currentRoom.members.count;
}
- (id)tableView:(NSTableView *)tv objectValueForTableColumn:(NSTableColumn *)c row:(NSInteger)row {
    return row < (NSInteger)self.currentRoom.members.count ? self.currentRoom.members[row] : @"";
}
- (void)openQuery:(id)sender {
    NSInteger row = self.memberTable.clickedRow;
    if (row < 0 || row >= (NSInteger)self.currentRoom.members.count) return;
    NSString *nick = BareNick(self.currentRoom.members[row]);
    if (![nick isEqualToString:self.irc.nick])
        [self switchToRoom:[self roomNamed:nick create:YES]];
}
- (NSString *)selectedMemberNick {
    NSInteger row = self.memberTable.selectedRow;
    if (row < 0 || row >= (NSInteger)self.currentRoom.members.count) return nil;
    return BareNick(self.currentRoom.members[row]);
}

- (void)connect:(id)sender {
    NSString *server = self.serverField.stringValue, *nick = self.nickField.stringValue;
    NSString *channel = self.channelField.stringValue;
    int port = self.portField.intValue ?: 6697;
    if (!server.length || !nick.length || !channel.length) {
        NSBeep(); return;
    }
    if (![channel hasPrefix:@"#"]) channel = [@"#" stringByAppendingString:channel];
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    [ud setObject:server forKey:@"server"];
    [ud setObject:self.portField.stringValue forKey:@"port"];
    [ud setObject:nick forKey:@"nick"];
    [ud setObject:channel forKey:@"channel"];
    [ud setObject:[NSString stringWithUTF8String:CCCastName((int)self.selfCast)]
           forKey:@"character"];
    [ud setBool:self.autoBox.state == NSControlStateValueOn forKey:@"autoconnect"];
    kcSet([NSString stringWithFormat:@"%@|%@", server, nick], self.passField.stringValue);

    [self.reconnectTimer invalidate]; self.reconnectTimer = nil;
    if (self.irc) {   // switching servers from Settings: tear the old session down
        IRCClient *old = self.irc;
        self.irc = nil;
        [old sendLine:@"QUIT :Switching servers"];
        [old close];
        CCUsePage(self.lobbyPage);
        for (Room *r in self.rooms) CCFreePage(r.page);
        [self.rooms removeAllObjects];
        self.currentRoom = nil;
    }
    self.userQuit = NO;
    self.sessionUp = NO;
    self.pendingModes = [NSMutableDictionary dictionary];
    self.irc = [IRCClient new];
    self.irc.nick = nick;
    self.irc.channel = channel;
    self.irc.password = self.passField.stringValue;
    __weak AppDelegate *wself = self;
    __weak IRCClient *wclient = self.irc;
    self.irc.onStatus = ^(NSString *msg) { wself.statusLabel.stringValue = msg; };
    self.irc.onJoined = ^{
        wself.sessionUp = YES;
        wself.reconnectDelay = 0;
        [wself showBar:2];
        wself.window.title = [NSString stringWithFormat:@"Internet Relay Comic — %@", server];
        for (Room *r in wself.rooms)   // reconnect: rejoin the other channels too
            if (r.isChannel && [r.name caseInsensitiveCompare:wself.irc.channel] != NSOrderedSame)
                [wself.irc sendLine:[@"JOIN " stringByAppendingString:r.name]];
    };
    self.irc.onClosed = ^(NSString *why) {
        if (wself.irc && wself.irc != wclient) return;   // a replaced session going away
        BOOL wasUp = wself.sessionUp;
        wself.sessionUp = NO;
        wself.irc = nil;
        wself.window.title = @"Internet Relay Comic";
        if (wasUp && !wself.userQuit) {
            [wself scheduleReconnect:why];
        } else {
            CCUsePage(wself.lobbyPage);   // back to the pre-connect page
            for (Room *r in wself.rooms) CCFreePage(r.page);
            [wself.rooms removeAllObjects];
            wself.currentRoom = nil;
            [wself showBar:0];
            [wself.pageView relayout];
        }
    };
    self.irc.onPresence = ^(NSString *cmd, NSString *n, NSArray<NSString *> *p) {
        [wself presence:cmd nick:n params:p];
    };
    self.irc.onMessage = ^(NSString *from, NSString *target, NSString *text, int mode, BOOL isNotice) {
        AppDelegate *s = wself; if (!s) return;
        if ([from isEqualToString:s.irc.nick]) {   // echo-message of our own line
            NSNumber *m = s.pendingModes[text];
            if (m) { mode = m.intValue; [s.pendingModes removeObjectForKey:text]; }
            // whispers go out targeted at the peer but belong in the page you sent from
            Room *r = (m && mode == 2 && s.currentRoom.isChannel) ? s.currentRoom
                    : [s roomNamed:target create:YES];
            [s renderRoom:r from:from text:text mode:mode];
            return;
        }
        if ([[[NSUserDefaults standardUserDefaults] arrayForKey:@"ignore"]
                containsObject:from.lowercaseString]) return;
        BOOL toMe = [target caseInsensitiveCompare:s.irc.nick] == NSOrderedSame;
        Room *r;
        if (!toMe)          r = [s roomNamed:target create:YES];  // channel traffic
        else if (isNotice)  r = [s roomNamed:from create:NO];     // notices don't open tabs
        else                r = [s roomNamed:from create:YES];    // a real PM does
        if (!r) {   // homeless notice (NickServ etc.) → event strip
            if (s.currentRoom) [s event:[NSString stringWithFormat:@"%@: %@", from, text]
                                   room:s.currentRoom];
            return;
        }
        [s renderRoom:r from:from text:text mode:mode];
        if (!s.window.keyWindow &&
            (toMe || [text rangeOfString:s.irc.nick options:NSCaseInsensitiveSearch].location != NSNotFound)) {
            s.mentions++;
            NSApp.dockTile.badgeLabel = [NSString stringWithFormat:@"%d", s.mentions];
            [NSApp requestUserAttention:NSInformationalRequest];
        }
    };
    [self showBar:1];
    [self.irc connectTo:server port:port];
}

// Drop mid-session (wifi hop, laptop sleep, netsplit): retry with capped backoff.
// Only fires after a successful join — a failed first connect goes back to the form.
- (void)scheduleReconnect:(NSString *)why {
    self.reconnectDelay = self.reconnectDelay ? MIN(self.reconnectDelay * 2, 60) : 5;
    [self showBar:1];
    self.statusLabel.stringValue = [NSString stringWithFormat:@"%@ — reconnecting in %ds...",
                                    why, self.reconnectDelay];
    __weak AppDelegate *wself = self;
    self.reconnectTimer = [NSTimer scheduledTimerWithTimeInterval:self.reconnectDelay
        repeats:NO block:^(NSTimer *t) { [wself connect:nil]; }];
}

- (void)disconnect:(id)sender {
    if (!self.irc) return;
    self.userQuit = YES;
    [self.irc sendLine:@"QUIT :Internet Relay Comic"];
    [self.irc close];
}

- (void)cancelConnect:(id)sender {
    if (self.reconnectTimer) {   // cancel a pending reconnect countdown
        [self.reconnectTimer invalidate]; self.reconnectTimer = nil;
        [self showBar:0];
        return;
    }
    self.userQuit = YES;
    [self.irc close];
}

- (void)sendChunks:(NSString *)text to:(NSString *)target mode:(int)mode renderIn:(Room *)r {
    for (NSString *chunk in [self.irc privmsg:target text:text]) {
        if (self.irc.echoEnabled)
            self.pendingModes[chunk] = @(mode);   // render on the server's echo
        else if (r)
            [self renderRoom:r from:self.irc.nick text:chunk mode:mode];
    }
}

- (void)send:(id)sender {
    NSString *text = self.field.stringValue;
    Room *cur = self.currentRoom;
    if (!text.length || !self.irc || !cur) return;
    self.field.stringValue = @"";
    int mode = (int)self.modePopup.indexOfSelectedItem;
    if ([text hasPrefix:@"/"]) {
        // /msg NickServ REGISTER|IDENTIFY..., /join, /close, anything else raw.
        NSRange sp = [text rangeOfString:@" "];
        NSString *cmd = [(sp.location == NSNotFound ? [text substringFromIndex:1]
                          : [text substringWithRange:NSMakeRange(1, sp.location - 1)]) uppercaseString];
        NSString *rest = sp.location == NSNotFound ? @"" : [text substringFromIndex:sp.location + 1];
        if ([cmd isEqualToString:@"ME"]) {
            [self.irc sendLine:[NSString stringWithFormat:@"PRIVMSG %@ :\x01" @"ACTION %@\x01",
                                cur.name, rest]];
            if (!self.irc.echoEnabled)   // else the server's echo renders it (as ACTION)
                [self renderRoom:cur from:self.irc.nick text:rest mode:3];
        } else if ([cmd isEqualToString:@"MSG"]) {
            NSRange sp2 = [rest rangeOfString:@" "];
            if (sp2.location == NSNotFound) return;
            [self sendChunks:[rest substringFromIndex:sp2.location + 1]
                          to:[rest substringToIndex:sp2.location] mode:2 renderIn:cur];
        } else if ([cmd isEqualToString:@"JOIN"]) {
            NSString *chan = [rest hasPrefix:@"#"] ? rest : [@"#" stringByAppendingString:rest];
            [self.irc sendLine:[NSString stringWithFormat:@"JOIN %@", chan]];
        } else if ([cmd isEqualToString:@"CLOSE"]) {   // close a query tab
            if (!cur.isChannel && self.rooms.count > 1) {
                [self.rooms removeObject:cur];
                [self switchToRoom:self.rooms.firstObject];
            }
        } else if ([cmd isEqualToString:@"IGNORE"] || [cmd isEqualToString:@"UNIGNORE"]) {
            NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
            NSMutableArray *ig = [[ud arrayForKey:@"ignore"] mutableCopy] ?: [NSMutableArray array];
            NSString *n = [rest stringByTrimmingCharactersInSet:
                           NSCharacterSet.whitespaceCharacterSet].lowercaseString;
            if (!n.length) {
                [self event:(ig.count ? [@"Ignoring: " stringByAppendingString:
                                         [ig componentsJoinedByString:@", "]]
                                      : @"Ignore list is empty") room:cur];
                return;
            }
            if ([cmd isEqualToString:@"IGNORE"] && ![ig containsObject:n]) [ig addObject:n];
            if ([cmd isEqualToString:@"UNIGNORE"]) [ig removeObject:n];
            [ud setObject:ig forKey:@"ignore"];
            [self event:[NSString stringWithFormat:@"%@ %@", cmd.capitalizedString, n] room:cur];
        } else if ([cmd isEqualToString:@"HELP"]) {
            NSAlert *a = [NSAlert new];
            a.messageText = @"Slash commands";
            a.informativeText =
                @"/me action — emote\n"
                 "/msg nick text — private message (NickServ REGISTER/IDENTIFY etc.)\n"
                 "/join #channel — join, opens a tab\n"
                 "/close — close this query tab\n"
                 "/ignore [nick], /unignore nick — mute someone\n"
                 "/images on|off — embed posted images (off = privacy)\n"
                 "/quit [message] — disconnect\n"
                 "Anything else is sent raw (/nick, /part, /topic, /whois...).\n\n"
                 "Whisper mode sends privately to the member selected in the sidebar.\n"
                 "The wheel sets your pose for the next message; center = automatic.";
            [a beginSheetModalForWindow:self.window completionHandler:nil];
        } else if ([cmd isEqualToString:@"IMAGES"]) {   // /images on|off — privacy toggle
            BOOL on = ![rest.lowercaseString isEqualToString:@"off"];
            [[NSUserDefaults standardUserDefaults] setBool:on forKey:@"embedImages"];
            [self event:(on ? @"Image embedding on" : @"Image embedding off (URLs become [www])")
                   room:cur];
        } else if ([cmd isEqualToString:@"QUIT"]) {
            self.userQuit = YES;
            [self.irc sendLine:rest.length ? [@"QUIT :" stringByAppendingString:rest] : @"QUIT"];
        } else {   // ponytail: everything else passes through raw (/nick, /part, /topic...)
            [self.irc sendLine:rest.length ? [NSString stringWithFormat:@"%@ %@", cmd, rest] : cmd];
        }
        return;
    }
    NSString *target = cur.name;
    if (mode == 2 && cur.isChannel) {   // whisper: private line to the selected member
        NSString *sel = [self selectedMemberNick];
        if (!sel || [sel isEqualToString:self.irc.nick]) {
            [self event:@"Whisper: select someone in the member list first" room:cur];
            NSBeep();
            return;
        }
        target = sel;
    }
    // ponytail: Think goes out as plain PRIVMSG — peers see plain text until the
    // Comic Chat metadata encoding (ircproto.cpp) is ported for interop.
    [self sendChunks:text to:target mode:mode renderIn:cur];
}

- (void)applicationWillTerminate:(NSNotification *)n {
    self.userQuit = YES;
    [self.irc sendLine:@"QUIT :Internet Relay Comic"];
    [self.irc close];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return YES; }
@end

// Protocol-parser self-check: feed canned server bytes (split mid-line to test
// buffering) and assert the callbacks. Fails loudly if the parser breaks.
static int IRCTest(void) {
    IRCClient *c = [IRCClient new];
    c.nick = @"me"; c.channel = @"#c"; c.password = @"pw";
    NSMutableArray *msgs = [NSMutableArray array], *sent = [NSMutableArray array],
                   *pres = [NSMutableArray array];
    __block BOOL didJoin = NO;
    c.onStatus = ^(NSString *s) {};
    c.onJoined = ^{ didJoin = YES; };
    c.onClosed = ^(NSString *s) {};
    c.sendHook = ^(NSString *l) { [sent addObject:l]; };
    c.onPresence = ^(NSString *cmd, NSString *n, NSArray<NSString *> *p) {
        [pres addObject:[NSString stringWithFormat:@"%@|%@", cmd, n]];
    };
    c.onMessage = ^(NSString *n, NSString *target, NSString *t, int m, BOOL notice) {
        [msgs addObject:[NSString stringWithFormat:@"%@|%@|%@|%d", n, target, t, m]];
    };
    const char *feed =
        "PING :srv1\r\n"
        ":srv CAP * LS * :away-notify account-tag\r\n"          // multiline LS
        ":srv CAP * LS :sasl=PLAIN,EXTERNAL echo-message\r\n"
        ":srv CAP * ACK :sasl echo-message away-notify\r\n"
        "AUTHENTICATE +\r\n"
        ":srv 903 me :SASL authentication successful\r\n"
        ":srv 433 * me :Nickname is already in use.\r\n"
        "@time=2026-07-19T00:00:00Z :srv 001 me_ :Welcome\r\n"  // tagged line
        ":me_!u@h JOIN #c\r\n"
        ":bob!u@h PRIVMSG #c :hel"; // split mid-line
    [c ingest:[NSData dataWithBytes:feed length:strlen(feed)]];
    assert([sent containsObject:@"CAP REQ :sasl echo-message away-notify"]);
    assert([sent containsObject:@"AUTHENTICATE PLAIN"]);
    assert([sent containsObject:@"AUTHENTICATE bWUAbWUAcHc="]);  // base64("me\0me\0pw")
    assert([sent containsObject:@"CAP END"]);
    assert([sent containsObject:@"PONG :srv1"]);
    assert([sent containsObject:@"JOIN #c"]);
    assert(c.echoEnabled);
    const char *feed2 =
        "lo\r\n"
        ":bob!u@h PRIVMSG #c :\x01" "ACTION waves\x01\r\n"
        ":NickServ!s@s NOTICE me_ :You are now identified\r\n"
        ":bob!u@h PRIVMSG me_ :psst\r\n"
        ":srv 353 me_ = #c :@op me_ bob\r\n"
        ":carol!u@h JOIN #c\r\n"
        ":carol!u@h NICK :carol2\r\n"
        ":carol2!u@h PART #c\r\n"
        ":bob!u@h QUIT :bye\r\n"
        ":eve!u@h PRIVMSG #c :\x02" "bold\x02 \x03" "04red\x03 ok\r\n";
    [c ingest:[NSData dataWithBytes:feed2 length:strlen(feed2)]];
    assert([c.nick isEqualToString:@"me_"]);
    assert(didJoin);
    NSArray *want = @[@"bob|#c|hello|0", @"bob|#c|waves|3",
                      @"NickServ|me_|You are now identified|2", @"bob|me_|psst|2",
                      @"eve|#c|bold red ok|0"];
    assert([msgs isEqualToArray:want]);
    NSArray *wantPres = @[@"JOIN|me_", @"353|srv", @"JOIN|carol",
                          @"NICK|carol", @"PART|carol2", @"QUIT|bob"];
    assert([pres isEqualToArray:wantPres]);
    // URL policy: inline URLs → [www]; a bare https image URL → image bubble
    [[NSUserDefaults standardUserDefaults] setBool:YES forKey:@"embedImages"];
    id ad = [AppDelegate new];
    NSString *l = nil, *f = nil;
    NSString *t = [ad processURLs:@"see https://a.b/c?x=1 and http://d.e/f" link:&l fetchImage:&f];
    assert([t isEqualToString:@"see [www] and [www]"]);
    assert([l isEqualToString:@"https://a.b/c?x=1"] && !f);
    l = f = nil;
    t = [ad processURLs:@"https://img.example/pic.jpg?big=1" link:&l fetchImage:&f];
    assert([f isEqualToString:@"https://img.example/pic.jpg?big=1"] && [t hasPrefix:@"[image]"]);
    l = f = nil;
    t = [ad processURLs:@"http://img.example/pic.jpg" link:&l fetchImage:&f];  // not https
    assert(!f && [t isEqualToString:@"[www]"]);

    // outgoing splitter: long text becomes multiple <=400-byte PRIVMSGs on word breaks
    NSString *lots = [@"" stringByPaddingToLength:900 withString:@"word " startingAtIndex:0];
    NSArray *chunks = [c privmsg:@"#c" text:lots];
    assert(chunks.count == 3);
    for (NSString *ch in chunks)
        assert([ch lengthOfBytesUsingEncoding:NSUTF8StringEncoding] <= 400);
    printf("irctest OK\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *artDir = NULL;
    const char *selftestOut = NULL;
    static char artBuf[1024];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest") && i + 1 < argc) selftestOut = argv[++i];
        else if (!strcmp(argv[i], "--irctest")) return IRCTest();
        else if (!strcmp(argv[i], "--welcometest") && i + 1 < argc) {   // render the launch strip
            const char *out = argv[++i];
            int cast = CCStart(artDir ?: "../comic-chat-main/v2.5-beta-1-modern/comicart");
            if (!cast) return 1;
            AppDelegate *d = [AppDelegate new];
            d.castCount = cast;
            [(id)d composeWelcome];
            return CCExportPNG(out) ? 0 : 1;
        }
        else artDir = argv[i];
    }
    if (!artDir) {   // no explicit path: bundled Resources/comicart, then the dev-tree default
        @autoreleasepool {
            NSString *bundled = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"comicart"];
            BOOL isDir = NO;
            if ([NSFileManager.defaultManager fileExistsAtPath:bundled isDirectory:&isDir] && isDir) {
                strlcpy(artBuf, bundled.fileSystemRepresentation, sizeof(artBuf));
                artDir = artBuf;
            }
        }
        if (!artDir) artDir = "../comic-chat-main/v2.5-beta-1-modern/comicart";
    }
    if (selftestOut)
        return CCSelftest(artDir, selftestOut);

    int cast = CCStart(artDir);
    if (!cast) {
        fprintf(stderr, "no .avb files loaded from %s\n", artDir);
        return 1;
    }
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        AppDelegate *delegate = [AppDelegate new];
        delegate.castCount = cast;
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
