#import <AppKit/AppKit.h>
#include <CommonCrypto/CommonDigest.h>
#include <zlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include "zoom_core.hpp"

static void resources(const Path& path) {
    auto packed = readFile(path);
    check(packed.size() > 4);
    uint32_t length;
    memcpy(&length, packed.data(), 4);
    check(length && length < 16*1024*1024);
    string raw(length, 0);
    uLongf size = length;
    check(uncompress((Bytef*)raw.data(), &size, (const Bytef*)packed.data()+4,
                     packed.size()-4) == Z_OK && size == length);
    parseResources(raw);
}

string sha(const string& bytes) {
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    check(bytes.size() <= UINT32_MAX);
    CC_SHA256(bytes.data(), (CC_LONG)bytes.size(), hash);
    string out;
    for (auto b : hash) for (int i : {b>>4,b&15}) out += "0123456789ABCDEF"[i];
    return out;
}

bool isAcf(const Path& path) {
    return !strcasecmp(path.extension().c_str(), ".acf");
}

void safePath(const Path& root, const Path& path) {
    for (Path p = path; p != root; p = p.parent_path()) {
        check(!p.empty() && p != p.parent_path());
        auto status = fs::symlink_status(p);
        check(p == path ? (fs::is_regular_file(status) || !fs::exists(status))
                        : fs::is_directory(status));
    }
}

void writeFile(const Path& path, const string& bytes, bool replace) {
    string temp = path.string() + ".XXXXXX";
    int fd = mkstemp(temp.data());
    if (fd < 0) throw runtime_error("create");
    try {
        struct stat info;
        if (replace && (stat(path.c_str(), &info) || fchmod(fd, info.st_mode & 0777)))
            throw runtime_error("permissions");
        for (size_t pos = 0; pos < bytes.size();) {
            auto n = write(fd, bytes.data()+pos, bytes.size()-pos);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw runtime_error("write");
            pos += n;
        }
        if (fsync(fd)) throw runtime_error("sync");
        int result = close(fd);
        fd = -1;
        if (result || renamex_np(temp.c_str(), path.c_str(), replace ? 0 : RENAME_EXCL))
            throw runtime_error("rename");
    } catch (...) {
        if (fd >= 0) close(fd);
        unlink(temp.c_str());
        throw;
    }
}

void offline() {
    for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications)
        if ([app.executableURL.lastPathComponent.lowercaseString isEqual:@"x-plane"])
            throw wstring(tr(L"请先关闭 X-Plane。", L"Close X-Plane first."));
}

static NSString *display(const wstring& s) {
    return [[NSString alloc] initWithBytes:s.data() length:s.size()*sizeof(wchar_t)
                                 encoding:NSUTF32LittleEndianStringEncoding];
}

@interface Installer : NSObject <NSApplicationDelegate, NSWindowDelegate> {
    NSWindow *window;
    NSTextField *folder, *label, *status, *heading;
    NSButton *browse, *install, *removeModel, *restore, *language;
    BOOL busy;
}
@end

@implementation Installer
- (void)refresh {
    heading.stringValue = zh ? @"支持的机型" : @"Supported aircraft";
    label.stringValue = zh ? @"机模目录（包含 .acf 文件）" : @"Aircraft folder containing the .acf file";
    status.stringValue = zh ? @"操作前请关闭 X-Plane。" : @"Close X-Plane before making changes.";
    language.title = zh ? @"English" : @"简体中文";
    browse.title = zh ? @"浏览…" : @"Browse…";
    install.title = zh ? @"添加OANS模型" : @"Add OANS model";
    removeModel.title = zh ? @"删除OANS模型" : @"Remove OANS model";
    restore.title = zh ? @"还原备份" : @"Restore backup";
}

- (void)toggle:(id)sender {
    zh = !zh;
    [NSUserDefaults.standardUserDefaults setBool:zh forKey:@"Chinese"];
    [self refresh];
}

- (void)pick:(id)sender {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK) self->folder.stringValue = panel.URL.path;
    }];
}

- (void)runOperation:(Operation)operation path:(NSString *)path {
    busy = YES;
    folder.enabled = browse.enabled = language.enabled = install.enabled = removeModel.enabled = restore.enabled = NO;
    status.stringValue = zh ? @"正在校验和处理机模文件…" : @"Checking and processing aircraft files…";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString *message;
        BOOL success = NO;
        try {
            auto model = change(path.fileSystemRepresentation, operation);
            message = display(model + completed(operation)
                                    + tr(L" 请重新启动 X-Plane。", L" Restart X-Plane."));
            success = YES;
        } catch (const wstring& error) {
            message = display(error);
        } catch (...) {
            message = zh ? @"请检查机模版本、目录和读写权限。" : @"Check aircraft version, folder and file permissions.";
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            self->busy = NO;
            for (NSControl *control in @[self->folder,self->browse,self->language,self->install,self->removeModel,self->restore])
                control.enabled = YES;
            [self refresh];
            NSAlert *alert = [NSAlert new];
            alert.alertStyle = success ? NSAlertStyleInformational : NSAlertStyleWarning;
            if (!success && operation == Operation::remove) {
                alert.messageText = zh ? @"删除OANS模型失败" : @"Could not remove OANS model";
                alert.informativeText = message;
            } else {
                alert.messageText = message;
            }
            [alert beginSheetModalForWindow:self->window completionHandler:nil];
        });
    });
}

- (void)start:(id)sender {
    if (busy) return;
    NSString *path = folder.stringValue.stringByExpandingTildeInPath;
    if (!path.length) { [self pick:nil]; return; }
    if (sender != restore) {
        const auto operation = sender == removeModel ? Operation::remove : Operation::add;
        [self runOperation:operation path:path];
        return;
    }
    NSAlert *alert = [NSAlert new];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = restore.title;
    alert.informativeText = display(restoreWarning());
    [alert addButtonWithTitle:zh ? @"取消" : @"Cancel"];
    [alert addButtonWithTitle:restore.title];
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse result) {
        if (result == NSAlertSecondButtonReturn) [self runOperation:Operation::restoreBackup path:path];
    }];
}

- (BOOL)windowShouldClose:(NSWindow *)sender { return !busy; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    return busy ? NSTerminateCancel : NSTerminateNow;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app { return YES; }

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    zh = [prefs objectForKey:@"Chinese"] ? [prefs boolForKey:@"Chinese"]
                                         : [NSLocale.preferredLanguages.firstObject hasPrefix:@"zh"];
    try {
        resources(NSBundle.mainBundle.resourcePath.fileSystemRepresentation / Path("zoom.bin"));
    } catch (...) {
        NSAlert *alert = [NSAlert new];
        alert.messageText = zh ? @"安装资源损坏。" : @"Invalid installer resources.";
        [alert runModal];
        [NSApp terminate:nil];
        return;
    }
    window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,550,270)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
        backing:NSBackingStoreBuffered defer:NO];
    window.title = @"OANS  /  ZOOM";
    window.delegate = self;
    window.releasedWhenClosed = NO;
    auto text = [&](NSString *value, int y) {
        NSTextField *field = [NSTextField labelWithString:value];
        field.frame = NSMakeRect(22,y,506,20);
        [window.contentView addSubview:field];
        return field;
    };
    auto button = [&](SEL action, int x, int y, int width) {
        NSButton *b = [NSButton buttonWithTitle:@"" target:self action:action];
        b.frame = NSMakeRect(x,y,width,32);
        [window.contentView addSubview:b];
        return b;
    };
    heading = text(@"",230);
    heading.font = [NSFont boldSystemFontOfSize:14];
    text(@"ToLiss       A320  ·  A321  ·  A330-900  ·  A340-600",202);
    text(@"LR              A330-300                 Calibra      A330-200",180);
    label = text(@"",143);
    folder = [[NSTextField alloc] initWithFrame:NSMakeRect(24,112,393,24)];
    folder.usesSingleLineMode = YES;
    [window.contentView addSubview:folder];
    status = text(@"",79);
    status.textColor = NSColor.secondaryLabelColor;
    language = button(@selector(toggle:),422,224,110);
    browse = button(@selector(pick:),422,108,110);
    install = button(@selector(start:),22,22,165);
    removeModel = button(@selector(start:),192,22,165);
    restore = button(@selector(start:),362,22,170);
    install.keyEquivalent = @"\r";
    [self refresh];
    [window center];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
@end

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        __attribute__((objc_precise_lifetime)) Installer *delegate = [Installer new];
        NSApp.delegate = delegate;
        NSMenu *menu = [NSMenu new];
        NSMenu *app = [NSMenu new], *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
        [menu addItemWithTitle:@"" action:NULL keyEquivalent:@""].submenu = app;
        [menu addItemWithTitle:@"" action:NULL keyEquivalent:@""].submenu = edit;
        [app addItemWithTitle:@"Quit ZoomInstaller" action:@selector(terminate:) keyEquivalent:@"q"];
        [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
        [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
        [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
        [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
        NSApp.mainMenu = menu;
        [NSApp run];
        return 0;
    }
}
