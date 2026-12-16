import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

/// A drag as Finder makes one -- a file URL on the drag pasteboard -- for
/// VALTZ_SNAPSHOT_FAKE_DROP: handed straight to a drop view, since a run
/// cannot move the pointer for a real one. On the DRAG pasteboard, as a
/// real drag is: the drop places read it there (DroppedMedia).
@MainActor
final class FakeDrag: NSObject, @preconcurrency NSDraggingInfo {
    let pasteboard: NSPasteboard
    var location: NSPoint
    let window: NSWindow

    private static func dragBoard() -> NSPasteboard {
        let pb = NSPasteboard(name: .drag)
        pb.clearContents()
        return pb
    }

    /// A file's drag as the Finder makes it: its FILE REFERENCE URL
    /// (file:///.file/id=...), as public.file-url and the Finder's own
    /// node type -- a path URL took drops a real drag did not.
    init(file: URL, at: NSPoint, window: NSWindow) {
        pasteboard = Self.dragBoard()
        Self.write(file, to: pasteboard)
        location = at
        self.window = window
    }

    /// A drag from a DOCK STACK: the file on a pasteboard of the drag's
    /// own, the named drag pasteboard left holding `stale` -- the last
    /// Finder drag's, as a real one leaves it.
    init(dock file: URL, stale: URL, at: NSPoint, window: NSWindow) {
        Self.write(stale, to: Self.dragBoard())
        pasteboard = NSPasteboard(name: NSPasteboard.Name(
            "com.tgous.valtz.snapshot-dock"))
        pasteboard.clearContents()
        Self.write(file, to: pasteboard)
        location = at
        self.window = window
    }

    private static func write(_ file: URL, to pb: NSPasteboard) {
        // Through Core Foundation: Swift's URL makes a reference a path.
        let s = CFURLCreateFileReferenceURL(nil, file as CFURL, nil)
            .map { CFURLGetString($0.takeRetainedValue()) as String }
            ?? file.absoluteString
        let item = NSPasteboardItem()
        item.setString(s, forType: .fileURL)
        item.setString(s, forType: NSPasteboard.PasteboardType(
            "com.apple.finder.node"))
        pb.writeObjects([item])
    }

    /// A row's drag: its text, as NSItemProvider(object: NSString) has it.
    init(text: String, at: NSPoint, window: NSWindow) {
        pasteboard = Self.dragBoard()
        pasteboard.writeObjects([text as NSString])
        location = at
        self.window = window
    }

    /// A drag from outside (`kind` "data:", "link:", "text:"): a file's
    /// bytes under its type beside a link naming it, as a browser's
    /// picture without its promise; a link alone; words.
    init(outside kind: String, _ value: String, at: NSPoint,
         window: NSWindow) {
        pasteboard = Self.dragBoard()
        let item = NSPasteboardItem()
        switch kind {
        case "data:":
            let u = URL(fileURLWithPath: value)
            if let t = UTType(filenameExtension: u.pathExtension),
               let d = try? Data(contentsOf: u) {
                item.setData(d, forType: NSPasteboard.PasteboardType(
                    t.identifier))
            }
            item.setString("https://example.com/media/"
                               + u.lastPathComponent, forType: .URL)
        case "link:":
            item.setString(value, forType: .URL)
            item.setString(value, forType: .string)
        default:
            item.setString(value, forType: .string)
        }
        pasteboard.writeObjects([item])
        location = at
        self.window = window
    }

    var draggingDestinationWindow: NSWindow? { window }
    var draggingSourceOperationMask: NSDragOperation { [.copy, .link, .generic] }
    var draggingLocation: NSPoint { location }
    var draggedImageLocation: NSPoint { location }
    var draggedImage: NSImage? { nil }
    var draggingPasteboard: NSPasteboard { pasteboard }
    var draggingSource: Any? { nil }
    var draggingSequenceNumber: Int { 4242 }
    func slideDraggedImage(to screenPoint: NSPoint) {}
    var draggingFormation: NSDraggingFormation = .default
    var animatesToDestination = false
    var numberOfValidItemsForDrop = 1
    func enumerateDraggingItems(
        options enumOpts: NSDraggingItemEnumerationOptions = [],
        for view: NSView?,
        classes classArray: [AnyClass],
        searchOptions: [NSPasteboard.ReadingOptionKey: Any] = [:],
        using block: (NSDraggingItem, Int, UnsafeMutablePointer<ObjCBool>)
            -> Void
    ) {
        let objects = pasteboard.readObjects(forClasses: classArray,
                                             options: searchOptions) ?? []
        var stop: ObjCBool = false
        for (i, o) in objects.enumerated() {
            guard let w = o as? NSPasteboardWriting else { continue }
            block(NSDraggingItem(pasteboardWriter: w), i, &stop)
            if stop.boolValue { break }
        }
    }
    var springLoadingHighlight: NSSpringLoadingHighlight { .none }
    func resetSpringLoading() {}
}
