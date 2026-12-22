// SPDX-License-Identifier: GPL-3.0-only
#include "ClipboardFiles.h"

#import <AppKit/AppKit.h>
#import <dispatch/dispatch.h>
#include <QCoreApplication>
#include <climits>
#include <memory>
#include <utility>

namespace {
// One offer backs all top-level items. Finder copies the contents of folders
// itself, so their descendants must not also appear as separate selections.
struct FileOffer {
    Aurora::Materialize materialize;
    int entryCount = 0;
    NSInteger revision = -1;
    bool requested = false;
    QStringList paths;

    QString pathFor(int selection, NSInteger currentRevision)
    {
        if (revision < 0 || revision != currentRevision)
            return {};
        if (!requested) {
            // The transfer may run a nested event loop. Reentrant requests
            // must neither start a second transfer nor see partial results.
            requested = true;
            QStringList result;
            try {
                result = materialize();
            } catch (...) {
                // Never unwind a transfer failure through AppKit or libdispatch.
                return {};
            }
            if (result.size() != entryCount)
                return {};
            for (const auto &path : result) {
                if (!path.startsWith(QLatin1Char('/')) || path.contains(QChar::Null))
                    return {};
            }
            paths = result;
        }
        if (paths.isEmpty())
            return {};
        return paths.at(selection);
    }
};
}

@interface AuroraClipboardURLProvider : NSObject <NSPasteboardItemDataProvider> {
@public
    std::shared_ptr<FileOffer> offer;
    int selection;
    bool directory;
}
@end

@implementation AuroraClipboardURLProvider
- (void)pasteboard:(NSPasteboard *)board item:(NSPasteboardItem *)item
    provideDataForType:(NSPasteboardType)type
{
    if (![type isEqualToString:NSPasteboardTypeFileURL])
        return;

    // AppKit needs a synchronous answer. Only a request for the promised
    // URL reaches this block, never a query for types or the echo marker.
    const auto state = offer;
    const int index = selection;
    const bool folder = directory;
    void (^provide)(void) = ^{
        @autoreleasepool {
            if (QCoreApplication::closingDown())
                return;
            const QString path = state->pathFor(index, board.changeCount);
            if (path.isEmpty() || board.changeCount != state->revision)
                return;
            NSURL *url = [NSURL fileURLWithPath:path.toNSString() isDirectory:folder];
            if (url)
                [item setString:url.absoluteString forType:type];
        }
    };
    if ([NSThread isMainThread])
        provide();
    else
        dispatch_sync(dispatch_get_main_queue(), provide);
}
@end

namespace Aurora {
bool offerClipboardFiles(const QList<ClipboardEntry> &entries, const QByteArray &marker,
                         Materialize materialize)
{
    if (![NSThread isMainThread] || QCoreApplication::closingDown() || entries.isEmpty()
        || entries.size() > INT_MAX || marker.isEmpty() || !materialize)
        return false;

    @autoreleasepool {
        auto state = std::make_shared<FileOffer>();
        state->materialize = std::move(materialize);
        state->entryCount = entries.size();
        NSMutableArray<NSPasteboardItem *> *items = [NSMutableArray array];
        NSData *identity = [NSData dataWithBytes:marker.constData() length:marker.size()];
        for (int i = 0; i < entries.size(); ++i) {
            const auto &entry = entries.at(i);
            if (entry.path.contains(QLatin1Char('/')))
                continue;

            NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
            AuroraClipboardURLProvider *provider = [[AuroraClipboardURLProvider alloc] init];
            provider->offer = state;
            provider->selection = i;
            provider->directory = entry.directory;
            const bool ready =
                [item setDataProvider:provider forTypes:@[NSPasteboardTypeFileURL]] &&
                [item setData:identity forType:@"application/x-aurora-clip-id"] &&
                [item setData:identity forType:@"com.trolltech.anymime.application--x-aurora-clip-id"] &&
                [item setData:[NSData data] forType:@"org.nspasteboard.TransientType"];
            if (ready)
                [items addObject:item];
#if !__has_feature(objc_arc)
            [provider release];
            [item release];
#endif
            if (!ready)
                return false;
        }
        if (!items.count)
            return false;

        NSPasteboard *board = NSPasteboard.generalPasteboard;
        [board clearContents];
        if (![board writeObjects:items])
            return false;
        state->revision = board.changeCount;
        return true;
    }
}
}
