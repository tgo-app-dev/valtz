import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The prompt's row, typing and input methods, the Prompt Editor's
// tabs and Markdown, sizes, Enhance, the asset on the stage.

extension AppDelegate {
    @MainActor
    func snapshotPrompt(_ m: AppModel, env: [String: String],
                        path: String, delay: Double) async {
        // The prompt row's media, by place (0 first): "focus=1"
        // (a click on it), "mention=0" (dragged into the text, at
        // its end), "move=2:0" (along the row), "remove=1",
        // "base=1" (its pencil badge), "whole=1" (a clip's or a
        // sound's scissors badge), "alone=1" (a RefMod's Latents
        // Only), "control=1" (a clip's Control Clip: printing
        // `snapshot: refs control control= model= running= unread=
        // cut=`), "key=1:last" (its menu's First
        // Frame, Last Frame, Not a Keyframe: first | last | none --
        // printing `snapshot: refs key=... keyframes=a>b roles=`)
        if let spec = env["VALTZ_SNAPSHOT_REFS"] {
            // A thumbnail's drag, its pointer scripted: `drag=n`
            // begun on the n-th, `over=n` onto another, `out` off
            // the row, `in` back, `drop` let go on the row,
            // `dropout` off it -- each printing the row's order.
            ReferenceRow.followsPointer = false
            for step in spec.split(separator: ";") {
                try? await Task.sleep(for: .milliseconds(500))
                let kv = step.split(separator: "=").map(String.init)
                let at = kv.count > 1 ? Int(kv[1]) : nil
                let ids = m.promptAttachments.map(\.id)
                var dragged = true
                switch kv[0] {
                case "drag" where at.map(ids.indices.contains)
                                    == true:
                    m.beginRowDrag(ids[at!])
                case "over" where at.map(ids.indices.contains)
                                    == true:
                    m.rowDragEntered(ids[at!])
                case "out": m.rowDragMoved(inRow: false)
                case "in": m.rowDragMoved(inRow: true)
                case "drop": m.endRowDrag(inRow: true)
                case "dropout": m.endRowDrag(inRow: false)
                default: dragged = false
                }
                if dragged {
                    try? await Task.sleep(for: .milliseconds(100))
                    FileHandle.standardError.write(Data(
                        "snapshot: refs \(step) order=\(m.promptAttachments.map(\.url.lastPathComponent).joined(separator: ",")) dragging=\(m.rowDrag.map { d in m.promptAttachments.first { $0.id == d.id }?.url.lastPathComponent ?? "?" } ?? "-") outside=\(m.rowDrag?.outside == true)\n".utf8))
                    continue
                }
                if kv[0] == "key", kv.count > 1 {
                    let p = kv[1].split(separator: ":").map(String.init)
                    let row = m.promptAttachments
                    if p.count == 2, let n = Int(p[0]),
                       row.indices.contains(n),
                       let role = KeyframeRole(rawValue: p[1]) {
                        m.setKeyframe(row[n].id, role)
                    }
                    try? await Task.sleep(for: .milliseconds(100))
                    let k = m.keyframes
                    let ends = (k?.first?.url.lastPathComponent ?? "")
                        + ">" + (k?.last?.url.lastPathComponent ?? "")
                    let roles = m.promptAttachments.map {
                        "\($0.url.lastPathComponent):"
                            + (m.keyframeRole($0)?.rawValue ?? "-")
                            + ":" + (m.referenceBadge($0) ?? "-")
                    }.joined(separator: ",")
                    FileHandle.standardError.write(Data(
                        "snapshot: refs \(step) keyframes=\(k == nil ? "-" : ends) roles=\(roles) offers=\(m.offersKeyframeRoles) lead=\(ComposerStack.summaryLead(m).replacingOccurrences(of: " ", with: "_"))\n".utf8))
                    continue
                }
                let args = (kv.count > 1 ? kv[1] : "")
                    .split(separator: ":").compactMap { Int($0) }
                let row = m.promptAttachments
                guard let n = args.first, row.indices.contains(n)
                else { continue }
                let id = row[n].id
                switch kv[0] {
                case "focus": m.toggleReferenceFocus(id)
                case "remove": m.removeReference(id)
                case "base": m.toggleBase(id)
                case "whole": m.toggleWhole(id)
                case "alone": m.toggleLatentsOnly(id)
                // "pin=n:12,2 s,last[/steps][/only]": the n-th pinned
                // there, as its card types it ("pin=n:" lets it go);
                // "pincard=n" its card opened; "held=n" its sound the
                // clip's soundtrack -- each printing `snapshot: refs pin
                // pins= sound= first= last= refs= model=`.
                case "pin", "pincard", "held":
                    if kv[0] == "held" {
                        m.toggleHeldSound(id)
                    } else if kv[0] == "pincard" {
                        m.openPins(id)
                    } else {
                        let f = kv[1].drop { $0 != ":" }.dropFirst()
                            .split(separator: "/").map(String.init)
                        m.setPin(id, frames: m.pinFrames(
                            typed: f.first ?? "") ?? [],
                                 steps: f.dropFirst().compactMap { Int($0) }
                                     .first ?? 0,
                                 only: f.contains("only"))
                    }
                    try? await Task.sleep(for: .milliseconds(200))
                    FileHandle.standardError.write(Data(
                        "snapshot: refs pin offered=\(m.offersPins(row[n])) pins=\(m.pinRequest.map { "\($0.item.url.lastPathComponent)@\($0.frame):\($0.steps)" }.joined(separator: ",")) sound=\(m.audioGuideItem?.url.lastPathComponent ?? "-") first=\(m.keyframes?.first?.url.lastPathComponent ?? "-") last=\(m.keyframes?.last?.url.lastPathComponent ?? "-") refs=\(m.usesReferences) read=\(m.referenceRequest.refs.count) badges=\(m.promptAttachments.map { m.referenceBadge($0) ?? "-" }.joined(separator: ",")) model=\(m.runningModel)\n".utf8))
                // "strength=n:0.3": the n-th control clip's strength
                // (its menu's Control Strength; "-" Custom's, shared).
                case "strength":
                    let v = Double(kv[1].split(separator: ":").last
                                       .map(String.init) ?? "") ?? -1
                    m.setControlStrength(id, v < 0 ? nil : v)
                // "control=n": the n-th, a clip, the one the new clip
                // follows (its menu's Control Clip).
                case "control":
                    m.toggleControl(id)
                    try? await Task.sleep(for: .milliseconds(100))
                    FileHandle.standardError.write(Data(
                        "snapshot: refs control control=\(m.controlItems.map { "\($0.url.lastPathComponent)@\(m.controlStrengthShown($0).map { String(format: "%.2f", $0) } ?? "custom")" }.joined(separator: "+")) several=\(m.controlsSeveral) offered=\(m.offersControl(row[n])) model=\(m.controlModel) running=\(m.runningModel) refs=\(m.usesReferences) unread=\(m.unreadVideoMedia.map(\.url.lastPathComponent).joined(separator: ",")) cut=\(String(format: "%.2f", m.controlCutSeconds))\n".utf8))
                // "mask=n": the n-th the inpaint mask (its menu's
                // Inpaint Mask); "makemask=n": a mask drawn over the
                // n-th clip (Make Inpaint Mask) -- each printing
                // `snapshot: refs mask mask= source= model= unread=
                // stage= markup=`.
                case "mask", "makemask":
                    if kv[0] == "mask" {
                        m.toggleInpaintMask(id)
                    } else {
                        m.makeInpaintMask(row[n])
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                    FileHandle.standardError.write(Data(
                        "snapshot: refs mask mask=\(m.inpaintMaskItem?.url.lastPathComponent ?? "-") source=\(m.inpaintSourceItem?.url.lastPathComponent ?? "-") model=\(m.controlModel) running=\(m.runningModel) unread=\(m.unreadVideoMedia.map(\.url.lastPathComponent).joined(separator: ",")) stage=\(m.markupAsset?.name ?? "-") markup=\(m.markupOpen) banner=\(m.banner ?? "-")\n".utf8))
                case "move" where args.count > 1:
                    m.moveReference(id, to: args[1])
                // "cursor=n:at": the words' caret put at `at`, then
                // the n-th medium's Insert at Cursor.
                case "cursor":
                    if let tv = m.promptTextView {
                        let at = args.count > 1 ? args[1]
                                                : tv.string.utf16.count
                        tv.setSelectedRange(NSRange(location: at,
                                                    length: 0))
                    }
                    m.mentionAtCursor(id)
                    print("snapshot: refs cursor can=\(m.canMentionAtCursor) text=\(m.promptTextView?.string.debugDescription ?? "-")")
                case "mention":
                    if let win = NSApp.windows.first(where: {
                           $0.isVisible }),
                       let root = win.contentView?.superview,
                       let tv = Self.find(PromptTextView.self,
                                          in: root) {
                        tv.insertMentions([id],
                                          at: tv.string.utf16.count)
                    }
                default: break
                }
            }
            try? await Task.sleep(for: .milliseconds(500))
        }
        // Text typed at the end of the prompt, a character at a time
        // (a tag typed whole becomes a tag).
        if let typed = env["VALTZ_SNAPSHOT_TYPE_TEXT"],
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview,
           let tv = Self.find(PromptTextView.self, in: root) {
            // The scripted prompt in the view first.
            try? await Task.sleep(for: .milliseconds(300))
            win.makeFirstResponder(tv)
            tv.setSelectedRange(NSRange(location: tv.string.utf16.count,
                                        length: 0))
            for ch in typed {
                tv.insertText(String(ch),
                              replacementRange: tv.selectedRange())
            }
            try? await Task.sleep(for: .milliseconds(300))
        }
        // An input method's composition, as one drives the text
        // view: the caret put somewhere, unconfirmed text marked
        // there and grown, then committed. Each step prints where
        // the marked text is and where its panel would go.
        if let script = env["VALTZ_SNAPSHOT_IME"],
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview,
           let tv = Self.find(PromptTextView.self, in: root) {
            try? await Task.sleep(for: .milliseconds(300))
            win.makeFirstResponder(tv)
            let none = NSRange(location: NSNotFound, length: 0)
            for step in script.split(separator: ";") {
                let parts = step.split(separator: ":", maxSplits: 1)
                let arg = parts.count > 1 ? String(parts[1]) : ""
                switch parts.first ?? "" {
                case "caret":
                    tv.setSelectedRange(NSRange(
                        location: min(Int(arg) ?? 0,
                                      tv.string.utf16.count),
                        length: 0))
                case "mark":
                    tv.setMarkedText(
                        arg,
                        selectedRange: NSRange(
                            location: arg.utf16.count, length: 0),
                        replacementRange: none)
                case "commit":
                    tv.insertText(arg, replacementRange: none)
                default:
                    continue
                }
                // As between keystrokes: the views update.
                try? await Task.sleep(for: .milliseconds(150))
                let m = tv.markedRange()
                let probe = m.location == NSNotFound
                    ? tv.selectedRange() : m
                let r = tv.firstRect(forCharacterRange: probe,
                                     actualRange: nil)
                let inWin = win.convertFromScreen(r)
                print("snapshot: ime \(step) sel=\(tv.selectedRange().location),\(tv.selectedRange().length) marked=\(m.location == NSNotFound ? "-" : "\(m.location),\(m.length)") panelX=\(Int(inWin.minX)) panelY=\(Int(win.frame.height - inWin.maxY)) text=\(tv.string.replacingOccurrences(of: "\n", with: "|"))")
            }
            try? await Task.sleep(for: .milliseconds(300))
        }
        // The same through a real input method: Pinyin selected,
        // key events posted to the window as typing sends them (the
        // input method composes in its own process), each step
        // printed; the input source put back after.
        if let script = env["VALTZ_SNAPSHOT_IME_KEYS"],
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview,
           let tv = Self.find(PromptTextView.self, in: root) {
            try? await Task.sleep(for: .milliseconds(300))
            win.makeFirstResponder(tv)
            let before = TISCopyCurrentKeyboardInputSource()
                .takeRetainedValue()
            let filter = [kTISPropertyInputSourceID as String:
                            "com.apple.inputmethod.SCIM.ITABC"]
                as CFDictionary
            NSApp.activate(ignoringOtherApps: true)
            win.makeKeyAndOrderFront(nil)
            if let list = TISCreateInputSourceList(filter, false)?
                .takeRetainedValue() as? [TISInputSource],
               let pinyin = list.first {
                let st = TISSelectInputSource(pinyin)
                print("snapshot: ime-key select=\(st)")
            }
            try? await Task.sleep(for: .milliseconds(500))
            let now = TISCopyCurrentKeyboardInputSource()
                .takeRetainedValue()
            if let id = TISGetInputSourceProperty(
                now, kTISPropertyInputSourceID) {
                let s = Unmanaged<CFString>.fromOpaque(id)
                    .takeUnretainedValue() as String
                print("snapshot: ime-key source=\(s) active=\(NSApp.isActive) context=\(tv.inputContext?.selectedKeyboardInputSource ?? "-")")
            }
            let codes: [Character: Int] = [
                "a": kVK_ANSI_A, "b": kVK_ANSI_B, "c": kVK_ANSI_C,
                "d": kVK_ANSI_D, "e": kVK_ANSI_E, "f": kVK_ANSI_F,
                "g": kVK_ANSI_G, "h": kVK_ANSI_H, "i": kVK_ANSI_I,
                "j": kVK_ANSI_J, "k": kVK_ANSI_K, "l": kVK_ANSI_L,
                "m": kVK_ANSI_M, "n": kVK_ANSI_N, "o": kVK_ANSI_O,
                "p": kVK_ANSI_P, "q": kVK_ANSI_Q, "r": kVK_ANSI_R,
                "s": kVK_ANSI_S, "t": kVK_ANSI_T, "u": kVK_ANSI_U,
                "v": kVK_ANSI_V, "w": kVK_ANSI_W, "x": kVK_ANSI_X,
                "y": kVK_ANSI_Y, "z": kVK_ANSI_Z, " ": kVK_Space,
                "^": kVK_Escape,
            ]
            func report(_ step: String) {
                let m = tv.markedRange()
                let marking = tv.hasMarkedText()
                let r = tv.firstRect(
                    forCharacterRange: marking ? m : tv.selectedRange(),
                    actualRange: nil)
                let inWin = win.convertFromScreen(r)
                var glyph = ""
                if marking, let lm = tv.layoutManager,
                   let tc = tv.textContainer {
                    let g = lm.glyphIndexForCharacter(at: m.location)
                    let frag = lm.lineFragmentRect(forGlyphAt: g,
                                                   effectiveRange: nil)
                    let loc = lm.location(forGlyphAt: g)
                    let box = lm.boundingRect(
                        forGlyphRange: lm.glyphRange(
                            forCharacterRange: m,
                            actualCharacterRange: nil),
                        in: tc)
                    let font = tv.textStorage?.attribute(
                        .font, at: m.location, effectiveRange: nil)
                        as? NSFont
                    glyph = " glyph=\(g) fragX=\(Int(frag.minX)) locX=\(Int(loc.x)) boxX=\(Int(box.minX)) font=\(font?.fontName ?? "-")"
                }
                print("snapshot: ime-key \(step)\(glyph) sel=\(tv.selectedRange().location),\(tv.selectedRange().length) marked=\(marking ? "\(m.location),\(m.length)" : "-") panelX=\(Int(inWin.minX)) panelY=\(Int(win.frame.height - inWin.maxY)) text=\(tv.string.replacingOccurrences(of: "\n", with: "|"))")
            }
            for step in script.split(separator: ";") {
                let parts = step.split(separator: ":", maxSplits: 1)
                let arg = parts.count > 1 ? String(parts[1]) : ""
                switch parts.first ?? "" {
                case "caret":
                    tv.setSelectedRange(NSRange(
                        location: min(Int(arg) ?? 0,
                                      tv.string.utf16.count),
                        length: 0))
                    try? await Task.sleep(for: .milliseconds(150))
                    report(String(step))
                case "keys":
                    for ch in arg.replacingOccurrences(
                        of: "_", with: " ") {
                        guard let code = codes[ch] else { continue }
                        // Backed by a CGEvent, as the window
                        // server's are: the input method reads it.
                        let src = CGEventSource(
                            stateID: .hidSystemState)
                        for down in [true, false] {
                            if let cg = CGEvent(
                                keyboardEventSource: src,
                                virtualKey: CGKeyCode(code),
                                keyDown: down),
                               let e = NSEvent(cgEvent: cg) {
                                win.sendEvent(e)
                            }
                        }
                        try? await Task.sleep(for: .milliseconds(250))
                        report("key \(ch == " " ? "space" : ch == "^" ? "esc" : String(ch))")
                    }
                default:
                    continue
                }
            }
            TISSelectInputSource(before)
            try? await Task.sleep(for: .milliseconds(300))
        }
        // A positional tag in the text selected (its editor opens)
        // -- the n-th -- and digits typed into it.
        if let v = env["VALTZ_SNAPSHOT_SELECT_TAG"], let n = Int(v),
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview,
           let tv = Self.find(PromptTextView.self, in: root),
           let storage = tv.textStorage {
            var at: [Int] = []
            storage.enumerateAttribute(
                .attachment,
                in: NSRange(location: 0, length: storage.length)
            ) { value, range, _ in
                if value is RefTagAttachment { at.append(range.location) }
            }
            if at.indices.contains(n) {
                win.makeFirstResponder(tv)
                tv.setSelectedRange(NSRange(location: at[n], length: 1))
                let right = tv.selectedRange()
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: tag at=\(at[n]) selection=\(right.location),\(right.length) later=\(tv.selectedRange().location),\(tv.selectedRange().length) tag=\(tv.selectedTag != nil)\n".utf8))
                if let digits = env["VALTZ_SNAPSHOT_TAG_TYPE"] {
                    for d in digits {
                        tv.insertText(String(d),
                                      replacementRange: tv.selectedRange())
                        try? await Task.sleep(for: .milliseconds(200))
                    }
                }
                try? await Task.sleep(for: .milliseconds(300))
                let pops = NSApp.windows.filter {
                    $0.isVisible && $0.className.contains("Popover")
                }
                // The editor drawn by AppKit beside the snapshot
                // (a popover is a window of its own).
                if let shot = env["VALTZ_SNAPSHOT"],
                   let v = pops.first?.contentView,
                   let rep = v.bitmapImageRepForCachingDisplay(
                       in: v.bounds) {
                    v.cacheDisplay(in: v.bounds, to: rep)
                    try? rep.representation(using: .png,
                                            properties: [:])?
                        .write(to: URL(fileURLWithPath: shot
                            .replacingOccurrences(of: ".png",
                                                  with: "-editor.png")))
                }
                FileHandle.standardError.write(Data(
                    "snapshot: tag selected=\(tv.selectedTag.map { $0.tag.tag } ?? "-") editor=\(pops.map { "#\($0.windowNumber)" }.joined(separator: ","))\n".utf8))
            }
        }
        // Immersive prompt editing (PromptStudio): Markdown drawn
        // or not; the mode entered; prompts opened as tabs
        // ("new:<text>" -- "\n" a line break -- "select:<n>",
        // "close:<n>", from 0); Markdown on the text ("sel:<at>,<n>",
        // "caret:<at>", "bold", "italic", "underline"); and back.
        if let v = env["VALTZ_SNAPSHOT_MARKDOWN"] {
            m.promptMarkdown = v != "0"
        }
        // The stage's corners: "square" or "round" (View › Round
        // Stage Corners).
        if let v = env["VALTZ_SNAPSHOT_STAGE_CORNERS"] {
            m.roundStageCorners = v != "square"
        }
        if env["VALTZ_SNAPSHOT_IMMERSIVE"] != nil {
            withAnimation(AppModel.motion) { m.enterImmersivePrompt() }
            try? await Task.sleep(for: .milliseconds(700))
        }
        // The Prompt Editor's settings popover ("1"; "custom": with
        // Favor's Custom, Tune's options inside it): how many
        // popovers are open, and the popover drawn to
        // <snapshot>-settings.png.
        if let v = env["VALTZ_SNAPSHOT_EDITOR_SETTINGS"],
           m.promptImmersive {
            m.showsGenerationSettings = true
            try? await Task.sleep(for: .milliseconds(700))
            if v == "custom" {
                m.choosePreference(.custom)
                if !m.showsTuning { m.toggleTuning() }
                try? await Task.sleep(for: .milliseconds(900))
            }
            let pops = NSApp.windows.filter {
                $0.isVisible && $0.className.contains("Popover")
            }
            if let shot = env["VALTZ_SNAPSHOT"],
               let v = pops.first?.contentView,
               let rep = v.bitmapImageRepForCachingDisplay(
                   in: v.bounds) {
                v.cacheDisplay(in: v.bounds, to: rep)
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: shot
                        .replacingOccurrences(of: ".png",
                                              with: "-settings.png")))
            }
            FileHandle.standardError.write(Data(
                "snapshot: editor-settings popovers=\(pops.count) tuning=\(m.showsTuning) size=\(pops.first.map { "\(Int($0.frame.width))x\(Int($0.frame.height))" } ?? "-")\n".utf8))
        }
        // The file panels' folders (FileHistory): "attach:<file>",
        // "export:<file>", "project:<file>" as a panel chose it,
        // "startover", "anonymous" (File › New Anonymous Project),
        // "open:<project>", "print" -- each printing where the
        // three panels would open.
        if let spec = env["VALTZ_SNAPSHOT_FILE_HISTORY"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "attach", "export", "project":
                    if let k = FileHistory(rawValue: kv[0]) {
                        m.rememberPanel(k, chose: URL(fileURLWithPath: arg))
                    }
                case "startover": m.startOver()
                case "anonymous": m.newAnonymousProject()
                case "open": m.openProject(path: arg)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(500))
                let at = FileHistory.allCases.map {
                    "\($0.rawValue)=\(m.panelFolder($0).path)"
                }.joined(separator: " ")
                print("snapshot: files \(step) anonymous=\(m.isAnonymous) \(at)")
            }
        }
        // Valtz left for another app (as a person going to the
        // Finder for a LoRA) that many seconds: whether Tune's
        // panel, and the popovers, stay open.
        // "<wait>:<seconds>": a pause first, for Valtz to be brought
        // to the front from outside (a run from a terminal never
        // is, and macOS lets no app take the front itself) --
        // without it, nothing is left.
        if let v = env["VALTZ_SNAPSHOT_LEAVE"],
           let secs = Double(v.split(separator: ":").last ?? "") {
            if v.contains(":"),
               let pause = Double(v.split(separator: ":")[0]) {
                print("snapshot: leave-pause pid=\(ProcessInfo.processInfo.processIdentifier)")
                try? await Task.sleep(for: .seconds(pause))
            }
            let wasActive = NSApp.isActive
            let before = NSApp.windows.filter {
                $0.isVisible && $0.className.contains("Popover")
            }.count
            // The Finder brought to the front, as a click there
            // would.
            NSRunningApplication.runningApplications(
                withBundleIdentifier: "com.apple.finder")
                .first?.activate()
            try? await Task.sleep(for: .seconds(secs))
            let after = NSApp.windows.filter {
                $0.isVisible && $0.className.contains("Popover")
            }.count
            print("snapshot: left wasActive=\(wasActive) active=\(NSApp.isActive) popovers=\(before)>\(after) tuning=\(m.showsTuning) settings=\(m.showsGenerationSettings)")
        }
        if let spec = env["VALTZ_SNAPSHOT_PROMPT_TABS"] {
            for op in spec.split(separator: ";") {
                let kv = op.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "new":
                    m.newPromptTab()
                    if !arg.isEmpty {
                        m.setPrompt(arg.replacingOccurrences(
                            of: "\\n", with: "\n"))
                    }
                case "select":
                    if let n = Int(arg) { m.selectPromptTab(n) }
                case "close":
                    if let n = Int(arg) { m.requestClosePromptTab(n) }
                // "open:<asset id>|newest": a text asset selected
                // in Assets; "type:<text>" typed over the open
                // tab's words; "retreat" another kind selected;
                // "shrink" the tab's way back to the box.
                case "open":
                    let a = arg == "newest"
                        ? m.assets.filter(\.isPrompt)
                            .max { $0.created < $1.created }
                        : m.asset(id: arg)
                    if let a { m.openTextAsset(a) }
                case "type":
                    m.setPrompt(arg.replacingOccurrences(
                        of: "\\n", with: "\n"))
                case "retreat": m.retreatFromEditor()
                case "shrink":
                    if m.promptImmersive && !m.activeTabDoNotApply {
                        m.toggleImmersivePrompt()
                    }
                // A tab's name: "edit:<i>" its header a field (as
                // a double-click makes it), "keys:<text>" typed
                // into what has the keyboard, "enter" / "esc";
                // "rename:<i>:<name>" the model's.
                case "edit":
                    if let n = Int(arg),
                       m.promptTabs.indices.contains(n) {
                        m.selectPromptTab(n)
                        m.renamingPromptTab = m.promptTabs[n].id
                    }
                case "keys", "enter", "esc":
                    let chars = kv[0] == "enter" ? "\r"
                        : kv[0] == "esc" ? "\u{1b}" : arg
                    for ch in chars {
                        let code: UInt16 = ch == "\r" ? 36
                            : ch == "\u{1b}" ? 53 : 0
                        if let w = m.editorWindow,
                           let e = NSEvent.keyEvent(
                               with: .keyDown, location: .zero,
                               modifierFlags: [], timestamp: 0,
                               windowNumber: w.windowNumber,
                               context: nil,
                               characters: String(ch),
                               charactersIgnoringModifiers:
                                   String(ch),
                               isARepeat: false, keyCode: code) {
                            w.sendEvent(e)
                        }
                        try? await Task.sleep(for: .milliseconds(40))
                    }
                // Typed into its text, as the keyboard types:
                // the editor being edited.
                case "typing":
                    if let win = m.editorWindow,
                       let root = win.contentView?.superview,
                       let tv = Self.find(PromptTextView.self,
                                          in: root) {
                        win.makeFirstResponder(tv)
                        tv.setSelectedRange(NSRange(
                            location: tv.string.utf16.count,
                            length: 0))
                        for ch in arg {
                            tv.insertText(String(ch),
                                          replacementRange:
                                              tv.selectedRange())
                        }
                    }
                // A locked tab's Duplicate and Edit.
                case "dup":
                    if let n = Int(arg) { m.duplicatePromptTab(n) }
                case "rename":
                    let parts = arg.split(separator: ":",
                                          maxSplits: 1,
                                          omittingEmptySubsequences:
                                              false)
                    if let n = Int(parts.first ?? "") {
                        m.renamePromptTab(
                            n, parts.count > 1 ? String(parts[1]) : "")
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: tabs \(op) immersive=\(m.promptImmersive) active=\(m.activePromptTab) tabs=\(m.promptTabs.indices.map { i in "\(i):\(m.tabDoNotApply(i) ? "look" : "edit")\(m.promptTabs[i].readOnly ? "-ro" : "")" }.joined(separator: ",")) shrink=\(m.promptImmersive && !m.activeTabDoNotApply) prompt=\(String(m.prompt.prefix(24)).replacingOccurrences(of: " ", with: "_")) prompts=\(m.assets.filter(\.isPrompt).count) titles=\(m.promptTabs.indices.map { m.promptTabTitle($0) }.joined(separator: "|").replacingOccurrences(of: " ", with: "_")) names=\(m.promptTabs.indices.map { m.promptTabName($0) ?? "-" }.joined(separator: "|").replacingOccurrences(of: " ", with: "_")) editing=\(m.promptTabs.firstIndex { $0.id == m.renamingPromptTab }.map(String.init) ?? "-") promptNames=\(m.assets.filter(\.isPrompt).map { ($0.isNamed ? "*" : "") + $0.name }.joined(separator: "|").replacingOccurrences(of: " ", with: "_")) focus=\(m.editorWindow?.firstResponder.map { String(describing: type(of: $0)) } ?? "-")\n".utf8))
            }
        }
        if let spec = env["VALTZ_SNAPSHOT_MD"],
           let tv = m.promptTextView {
            tv.window?.makeFirstResponder(tv)
            // What the text view is as code: its language, type,
            // gutter, the brackets marked, the toolbar's words.
            func report(_ tag: String) {
                let scroll = tv.enclosingScrollView
                let ruler = scroll?.verticalRulerView as? LineNumberRuler
                let ptv = tv as? PromptTextView
                let marks = (ptv?.bracketMarks ?? []).map { "\($0.location)" }
                    .joined(separator: "+")
                FileHandle.standardError.write(Data(
                    "snapshot: md \(tag) text=\(tv.string.replacingOccurrences(of: "\n", with: "|")) selection=\(tv.selectedRange().location),\(tv.selectedRange().length) code=\(ptv?.codeLanguage ?? "-") font=\(tv.typingAttributes[.font].map { ($0 as? NSFont)?.fontName ?? "-" } ?? "-") gutter=\(scroll?.rulersVisible == true ? "\(Int(ruler?.ruleThickness ?? 0))pt:\(ruler?.starts.count ?? 0)lines" : "-") brackets=\(marks.isEmpty ? "-" : marks)\(ptv?.bracketsMatched == false ? ":unmatched" : "") toolbar=\(m.promptCodeLanguage.map(CodeSyntax.title) ?? "words")\n".utf8))
            }
            for op in spec.split(separator: ";") {
                let kv = op.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let nums = (kv.count > 1 ? kv[1] : "")
                    .split(separator: ",").compactMap { Int($0) }
                switch kv[0] {
                case "sel" where nums.count == 2:
                    tv.setSelectedRange(NSRange(location: nums[0],
                                                length: nums[1]))
                case "caret" where nums.count == 1:
                    tv.setSelectedRange(NSRange(location: nums[0],
                                                length: 0))
                case "bold": tv.toggleMarkdown(.bold)
                case "italic": tv.toggleMarkdown(.italic)
                case "underline": tv.toggleMarkdown(.underline)
                // CODE (CodeEditing): Return and Tab as the keyboard's,
                // words typed at the caret, the look at a character.
                case "return":
                    tv.doCommand(by: #selector(NSResponder.insertNewline(_:)))
                case "tab":
                    tv.doCommand(by: #selector(NSResponder.insertTab(_:)))
                case "type" where kv.count > 1:
                    tv.insertText(kv[1], replacementRange:
                                      tv.selectedRange())
                case "state":
                    report("state")
                case "look" where nums.count == 1:
                    let ns = tv.string as NSString
                    if let st = tv.textStorage, nums[0] < ns.length {
                        let f = st.attribute(.font, at: nums[0],
                                             effectiveRange: nil) as? NSFont
                        let c = st.attribute(.foregroundColor, at: nums[0],
                                             effectiveRange: nil) as? NSColor
                        let named: [(String, NSColor)] = [
                            ("keyword", .systemPink), ("string", .systemRed),
                            ("number", .systemBlue),
                            ("comment", .secondaryLabelColor),
                            ("plain", .labelColor)]
                        let kind = named.first { $0.1 == c }?.0 ?? "-"
                        FileHandle.standardError.write(Data(
                            "snapshot: md-look \(nums[0]) char=\(ns.substring(with: NSRange(location: nums[0], length: 1))) kind=\(kind) font=\(f?.fontName ?? "-")\n".utf8))
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(200))
            }
            report("end")
        }
        if env["VALTZ_SNAPSHOT_EXIT_IMMERSIVE"] != nil {
            withAnimation(AppModel.motion) { m.exitImmersivePrompt() }
            try? await Task.sleep(for: .milliseconds(700))
        }
        // The output size: "portrait", "16:9", "large", or a
        // typed "1200x800" (after a base has brought its own).
        if let o = env["VALTZ_SNAPSHOT_ORIENTATION"],
           let o = Orientation(rawValue: o) { m.setOrientation(o) }
        if let r = env["VALTZ_SNAPSHOT_RATIO"],
           let r = AspectRatio(rawValue: r) { m.aspectRatio = r }
        if let c = env["VALTZ_SNAPSHOT_SIZE_CLASS"],
           let c = SizeClass.allCases.first(where: {
               "\($0)" == c
           }) { m.sizeChoice = c }
        if let t = env["VALTZ_SNAPSHOT_OUTPUT_SIZE"] {
            try? await Task.sleep(for: .milliseconds(300))
            m.setCustomSize(t)
        }
        // Clicks on the pencil badges of the prompt row's pictures
        // ("0,1": the first, then the second).
        if let list = env["VALTZ_SNAPSHOT_CLICK_BADGE"] {
            for n in list.split(separator: ",").compactMap({ Int($0) }) {
                try? await Task.sleep(for: .milliseconds(400))
                m.toggleBase(picture: n)
            }
            try? await Task.sleep(for: .milliseconds(400))
        }
        // The assistant's button with the box empty: the model's
        // prompt template, written for the row ("snapshot: outline
        // model= enabled= lines= text=", its line breaks as ⏎).
        if env["VALTZ_SNAPSHOT_OUTLINE"] != nil {
            try? await Task.sleep(for: .milliseconds(400))
            let enabled = m.assistantEnabled
            m.assistantPressed()
            try? await Task.sleep(for: .milliseconds(400))
            let lines = m.prompt.split(separator: "\n",
                                       omittingEmptySubsequences: false)
            FileHandle.standardError.write(Data(
                "snapshot: outline model=\(m.outlineModel?.id ?? "-") enabled=\(enabled) lines=\(lines.count) text=\(m.prompt.replacingOccurrences(of: "\n", with: "⏎"))\n".utf8))
        }
        // The assistant's rewrite: "show" waits for the
        // suggestion; "accept" also takes it.
        if let e = env["VALTZ_SNAPSHOT_ENHANCE"] {
            try? await Task.sleep(for: .milliseconds(400))
            m.enhance()
            // "stream": the suggestion caught while it is being
            // written (160 characters in) -- <snapshot>-stream.png,
            // drawn by AppKit -- then waited for as "show" is;
            // "stream-reject": Reject pressed right then.
            if e.hasPrefix("stream") {
                for _ in 0..<Int(delay * 20)
                where m.enhanceDraft.count < 160 && m.enhanced == nil {
                    try? await Task.sleep(for: .milliseconds(50))
                }
                let n = m.enhanceDraft.count
                let writing = m.suggestionWriting
                Self.drawWindow(to: path.replacingOccurrences(
                    of: ".png", with: "-stream.png"))
                FileHandle.standardError.write(Data(
                    "snapshot: stream draft=\(n) writing=\(writing)\n".utf8))
                if e == "stream-reject" {
                    m.dismissEnhanced()
                    try? await Task.sleep(for: .seconds(2))
                    FileHandle.standardError.write(Data(
                        "snapshot: rejected job=\(m.enhanceJob ?? "-") suggesting=\(m.suggesting) jobs=\(m.jobs.values.map(\.state).sorted())\n".utf8))
                }
            }
            for _ in 0..<Int(delay * 4) where m.enhanced == nil {
                try? await Task.sleep(for: .milliseconds(250))
            }
            // Its speed, the line under it while Show the Helper's
            // Speed is on (VALTZ_SNAPSHOT_AGENT_SPEED=1).
            FileHandle.standardError.write(Data(
                "snapshot: suggestion-speed shown=\(m.agentShowsSpeed) line=\(m.enhanced?.stats?.line ?? "-")\n".utf8))
            // The box's card: how tall its words stand, how tall
            // they are, its scroll bar ("snapshot: suggestion-card
            // text= doc= bar= cap=").
            try? await Task.sleep(for: .milliseconds(600))
            if let root = NSApp.windows.first(where: \.isVisible)?
                .contentView?.superview,
               let sv = Self.find(SuggestionScrollView.self,
                                  in: root) {
                FileHandle.standardError.write(Data(
                    "snapshot: suggestion-card text=\(Int(sv.frame.height)) doc=\(Int(sv.documentView?.frame.height ?? 0)) bar=\(sv.scrollerStyle == .legacy ? "legacy" : "overlay") cap=\(Int(SuggestionCard.textCap(window: m.editorRoom))) pictureRoom=\(Int(m.pictureRoom))/\(Int(m.editorRoom))\n".utf8))
            }
            if e == "accept" {
                m.acceptEnhanced()
                try? await Task.sleep(for: .milliseconds(600))
                print("snapshot: applied " + ValtzApp.appliedSummary(m))
            }
            // "review": the card's Prompt Editor button.
            if e == "review" {
                withAnimation(AppModel.motion) {
                    m.enterImmersivePrompt()
                }
                try? await Task.sleep(for: .milliseconds(800))
                FileHandle.standardError.write(Data(
                    "snapshot: suggestion-review immersive=\(m.promptImmersive) suggesting=\(m.suggesting) pane=\(Self.find(SuggestionTextView.self, in: NSApp.windows.first(where: \.isVisible)?.contentView?.superview ?? NSView()).map { $0.string.count } ?? -1)\n".utf8))
            }
        }
        // The suggestion beside the prompt, in the Prompt Editor:
        // words typed at its end ("type:<text>"), then "apply" or
        // "reject" -- its half closes.
        if let spec = env["VALTZ_SNAPSHOT_SUGGESTION"],
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview {
            try? await Task.sleep(for: .milliseconds(800))
            for op in spec.split(separator: ";") {
                let kv = op.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                switch kv[0] {
                case "type":
                    if let tv = Self.find(SuggestionTextView.self,
                                          in: root) {
                        win.makeFirstResponder(tv)
                        tv.setSelectedRange(NSRange(
                            location: tv.string.utf16.count,
                            length: 0))
                        tv.insertText(kv.count > 1 ? kv[1] : "",
                                      replacementRange:
                                          tv.selectedRange())
                    }
                case "apply":
                    m.acceptEnhanced()
                    print("snapshot: applied "
                          + ValtzApp.appliedSummary(m))
                case "reject": m.dismissEnhanced()
                // The page's two prompts: which one Start uses, what the
                // enhanced one is written in or as, Enhance again (waited
                // for), the editor left and opened again, Start.
                case "use":
                    m.promptUsesEnhanced = kv.last == "enhanced"
                case "lang": m.promptLanguage = kv.last ?? "en"
                case "form": m.promptForm = kv.last ?? "json"
                case "original": m.setPrompt(kv.count > 1 ? kv[1] : "")
                case "begin": m.enhance()  // not waited for
                case "enhance", "stop":
                    m.enhance()
                    if kv[0] == "stop" {
                        try? await Task.sleep(for: .seconds(3))
                        m.dismissEnhanced()
                    }
                    for _ in 0..<480 where m.enhanceJob != nil {
                        try? await Task.sleep(for: .milliseconds(250))
                    }
                case "leave": m.exitImmersivePrompt()
                case "enter": m.enterImmersivePrompt()
                case "start": m.start()
                case "pick": m.pickingReference = true
                case "wait":
                    try? await Task.sleep(for: .seconds(
                        Double(kv.last ?? "") ?? 1))
                case "draw":
                    Self.drawWindow(to: kv.last ?? "")
                default: break
                }
                FileHandle.standardError.write(Data(
                    "snapshot: prompt-page \(op.prefix(24)) used=\(m.usedEnhanced != nil ? "enhanced" : "original") stale=\(m.enhancedStale) lang=\(m.promptLanguage) form=\(m.promptForm) original=\(m.prompt.prefix(60).replacingOccurrences(of: "\n", with: "⏎")) enhanced=\(m.enhanced.map { String($0.prompt.prefix(70)).replacingOccurrences(of: "\n", with: "⏎") } ?? "-") asset=\(ValtzApp.appliedSummary(m)) tasks=\(m.tasks.count)\n".utf8))
                // An event through the app: the undo group the
                // typing opened ends with it, as with each key.
                if let ev = NSEvent.otherEvent(
                    with: .applicationDefined, location: .zero,
                    modifierFlags: [], timestamp: 0,
                    windowNumber: 0, context: nil, subtype: 0,
                    data1: 0, data2: 0) {
                    NSApp.postEvent(ev, atStart: false)
                }
                try? await Task.sleep(for: .milliseconds(600))
            }
        }
        if env["VALTZ_SNAPSHOT_DRAWER"] != nil {
            withAnimation(AppModel.motion) { m.openPanel = .generate }
        }
        // An asset on the simple stage as if just made: its id, or
        // "newest" / "newest-video" / "newest-image" /
        // "newest-audio".
        // The project set up from the inspector: "still:1024x768",
        // "timeline:832x480", "sound"; its output after a third
        // field, "timeline:832x480:rec2020,30,1,44100,prores4444"
        // (colour, fps, channels, sample rate, intermediate).
        if let spec = env["VALTZ_SNAPSHOT_NEW_PROJECT"] {
            let p = spec.split(separator: ":").map(String.init)
            let wh = (p.count > 1 ? p[1] : "").split(separator: "x")
                .compactMap { Int($0) }
            var o = OutputSettingsDTO()
            if p.count > 2 {
                let f = p[2].split(separator: ",").map(String.init)
                if !f.isEmpty { o.color = f[0] }
                if f.count > 1, let n = Int64(f[1]) { o.fps = [n, 1] }
                if f.count > 2, let c = Int(f[2]) { o.channels = c }
                if f.count > 3, let r = Int(f[3]) { o.sampleRate = r }
                if f.count > 4 { o.intermediate = f[4] }
            }
            m.setUpProject(p[0] == "still" ? .still
                           : p[0] == "sound" ? .sound : .timeline,
                           width: wh.first ?? 1024,
                           height: wh.last ?? 1024, output: o)
            try? await Task.sleep(for: .milliseconds(600))
        }
        if let which = env["VALTZ_SNAPSHOT_STAGE_ASSET"] {
            let made = m.assets.filter { $0.head > 0 && !$0.isDrawn }
            let a: AssetDTO? = switch which {
            case "newest": made.last
            case "newest-video": made.last { $0.kind == "video" }
            case "newest-image": made.last { $0.kind == "image" }
            case "newest-audio": made.last { $0.kind == "audio" }
            case "project": m.projectViews.first
            default: m.asset(id: which)
            }
            if let a { m.putOnStage(a) }
            try? await Task.sleep(for: .milliseconds(500))
            // A frame grabbed where the player is (after a seek):
            // its Grab Frame under the stage.
            if env["VALTZ_SNAPSHOT_GRAB"] != nil {
                if let f = env["VALTZ_SNAPSHOT_SEEK"].flatMap({
                    Int($0) }) {
                    m.seekVideo(to: f)
                    try? await Task.sleep(for: .milliseconds(600))
                }
                m.grabFrame()
                print("snapshot: grab frame=\(m.videoFrame) refs=\(m.promptAttachments.count)")
                try? await Task.sleep(for: .milliseconds(600))
            }
            // Continue's menu, opened under its button: its items.
            if env["VALTZ_SNAPSHOT_CONTINUE_MENU"] != nil {
                m.continueMenuRequest += 1
                try? await Task.sleep(for: .milliseconds(800))
                let items = ClipBarMenu.opened?.items.map {
                    $0.title + ($0.subtitle.map { " [\($0)]" } ?? "")
                } ?? []
                print("snapshot: continue-menu \(items.joined(separator: " | "))")
                ClipBarMenu.opened?.cancelTracking()
            }
            // The clip carried on: its Continue under the stage --
            // from its last N seconds (a guide), or "1" as it is;
            // "latent:N" from its kept latents, "through" through
            // its end (FL2VA), "cleaned" so, its guide cleaned.
            if let c = env["VALTZ_SNAPSHOT_CONTINUE"] {
                Self.continueScripted(m, c)
                try? await Task.sleep(for: .milliseconds(400))
                print("snapshot: continue \(c) refs=\(m.promptAttachments.map { $0.kind + ($0.continues ? ($0.fromLatents ? ($0.cleaned ? ">LC" : $0.through ? ">LT" : ">L") : ">") : "") }.joined(separator: ",")) model=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) running=\(m.runningModel) guided=\(m.guidedContinuation != nil) through=\(m.throughContinuation != nil)")
            }
            // ...and dragged from the stage into the prompt, as the
            // picture to edit.
            // What the stage shows, captured, as the drag does.
            if env["VALTZ_SNAPSHOT_EDIT_STAGE"] != nil {
                m.addStageToPrompt()
                try? await Task.sleep(for: .milliseconds(800))
            }
        }
    }
}
