// toovii-add: puts shows on a Tiivoo-2 microSD card for the Toovii player.
//
//     toovii-add ~/Movies/"Time Team" ~/Movies/"Some Show"   one folder = one show
//     toovii-add film.mp4                                     a video by itself
//     toovii-add ep*.mp4 --show "Bluey"
//     toovii-add --list                                       show what is on the card
//     toovii-add --install [TOOVII.BIN]                       put the player on the card
//
//     --card /Volumes/NAME   the card (found by itself if only one is in)
//     --fps 12               frames per second on the speaker
//     --loud                 keep the sound as loud as the source
//     --fit                  show the whole picture, with black bars
//     --again                convert videos that are already on the card
//
// Build:  swiftc -O toovii-add.swift -o toovii-add      Needs:  brew install ffmpeg
//
// The card ends up as you would lay it out by hand:
//
//     TOOVII.BIN                    the player (the speaker loads it at power-on)
//     VIDEOS/<Show>/<Episode>.tvv   named after your folder and your file
//
// Only the characters a card cannot hold in a name, \ / : * ? " < > |, become
// "_". Season folders inside a show's folder are read too. A folder that is
// itself called "Season 5" takes the show's name from its files
// ("Show - S05E01.mp4"). There is no list file: rename, move or delete things
// on the card in Finder.
//
// .TVV layout (little-endian):
//   0    512-byte header (see Header)
//   512  frames: raw 160x128 RGB565 big-endian, 40960 bytes each
//   ...  audio, 512-aligned: CBR MP3, 48 kHz, 128 kbit/s, no bit reservoir,
//        so every frame is 384 bytes, 24 ms, and decodes on its own
import Foundation

let W = 160, H = 128
let frameBytes = W * H * 2
let magic: UInt32 = 0x5456_5631          // "TVV1" read as a little-endian u32
let mp3Bytes = 384, mp3Micros = 24000    // one MP3 frame
let audioDelayMs = 120
let environment = ProcessInfo.processInfo.environment
// The speaker cannot reach past 2 GiB in a file (its seek takes a signed
// number): about 70 minutes at 12 frames a second. A longer video is put on
// the card in parts. (The TOOVII_... variables are for the tests.)
let maxBytes = environment["TOOVII_MAX_BYTES"].flatMap { Int($0) } ?? 0x7FF0_0000
// The speaker walks a file's chain of clusters to find a place in it; with
// small clusters that takes long near the end of a long video.
let minCluster = 16384
// The player keeps 127 characters of a name, and its list shows 5 lines of 25
// whole: a part's "(Part n)" must be within both.
let nameMax = 127, listChars = 25, listLines = 5
let videoTypes: Set = ["tvv", "mp4", "m4v", "mov", "mkv", "avi", "webm", "mpg", "mpeg", "ts", "wmv", "flv", "3gp"]
let playerFile = "TOOVII.BIN"
let files = FileManager.default

struct Failure: Error { let message: String }
func fail(_ message: String) -> Failure { Failure(message: message) }

// ---------- names and paths ----------

func join(_ folder: String, _ name: String) -> String { folder.hasSuffix("/") ? folder + name : folder + "/" + name }

func baseName(_ path: String) -> String {
    path.split(separator: "/").last.map(String.init) ?? path
}

/// "a.b.mp4" as "a.b" and "mp4"
func splitType(_ name: String) -> (stem: String, type: String) {
    guard let dot = name.lastIndex(of: "."), dot != name.startIndex else { return (name, "") }
    return (String(name[..<dot]), name[name.index(after: dot)...].lowercased())
}

func isFolder(_ path: String) -> Bool {
    var folder: ObjCBool = false
    return files.fileExists(atPath: path, isDirectory: &folder) && folder.boolValue
}

func isLink(_ path: String) -> Bool { (try? files.destinationOfSymbolicLink(atPath: path)) != nil }

func trimEnd(_ s: String) -> String {
    var u = s.unicodeScalars
    while let c = u.last, c == "." || c == " " { u.removeLast() }
    return String(u)
}

/// The name as a FAT card can hold it
func cardName(_ name: String) -> String {
    var u = String.UnicodeScalarView()
    for c in name.precomposedStringWithCanonicalMapping.unicodeScalars {
        u.append(c.value < 32 || "\\/:*?\"<>|".unicodeScalars.contains(c) ? "_" : c)
    }
    let s = trimEnd(String(u).trimmingCharacters(in: .whitespacesAndNewlines))
    return s.isEmpty ? "Untitled" : s
}

/// Sorts names with the numbers in them in order, as the player does
func inOrder(_ a: String, _ b: String) -> Bool {
    func pieces(_ s: String) -> [(number: Int, text: String)] {
        s.uppercased().matches(of: #/[0-9]+|[^0-9]+/#).map { (Int($0.output) ?? -1, String($0.output)) }
    }
    let x = pieces(a), y = pieces(b)
    for (p, q) in zip(x, y) {
        if p.number >= 0 && q.number >= 0 {
            if p.number != q.number { return p.number < q.number }
        } else if p.number >= 0 || q.number >= 0 {
            return p.number >= 0
        } else if p.text != q.text {
            return p.text.unicodeScalars.lexicographicallyPrecedes(q.text.unicodeScalars)
        }
    }
    return x.count < y.count
}

/// Every file under a folder, but hidden ones
func filesUnder(_ folder: String) -> [String] {
    var found: [String] = []
    for name in (try? files.contentsOfDirectory(atPath: folder)) ?? [] where !name.hasPrefix(".") {
        let path = join(folder, name)
        if !isFolder(path) {
            found.append(path)
        } else if !isLink(path) {
            found += filesUnder(path)
        }
    }
    return found
}

// ---------- which videos, and which show each is in ----------

struct Job { let source: String, show: String? }

/// The show a file names in "Show - S01E02 - Title"
func showNamed(by path: String) -> String? {
    baseName(path).firstMatch(of: #/^(.+?) - S[0-9]+E[0-9]+/#.ignoresCase())
        .map { $0.1.trimmingCharacters(in: .whitespaces) }
}

func plan(_ items: [String], show: String?) throws -> [Job] {
    var jobs: [Job] = []
    for item in items {
        if isFolder(item) {
            let videos = filesUnder(item).filter { videoTypes.contains(splitType(baseName($0)).type) }
                .sorted { inOrder(baseName($0), baseName($1)) }
            if videos.isEmpty { throw fail("no videos in \(item)") }
            let name = show ?? URL(fileURLWithPath: item).standardizedFileURL.lastPathComponent
            let season = show == nil && name.wholeMatch(of: #/(season|series|specials?|extras?|s)\s*[0-9]*/#.ignoresCase()) != nil
            for video in videos {
                guard let its = season ? showNamed(by: video) : name else {
                    throw fail("\"\(name)\" is a season folder and \(baseName(video)) does not name its show: pass --show \"Name\"")
                }
                jobs.append(Job(source: video, show: its))
            }
        } else if files.fileExists(atPath: item) {
            jobs.append(Job(source: item, show: show ?? showNamed(by: item)))
        } else {
            throw fail("not found: \(item)")
        }
    }
    return jobs
}

// ---------- other programs ----------

var running: Process?

func start(_ command: [String], stdin: Any = FileHandle.nullDevice, stdout: Any = FileHandle.nullDevice) throws -> Process {
    let p = Process()
    p.executableURL = URL(fileURLWithPath: "/usr/bin/env")
    p.arguments = command
    p.standardInput = stdin
    p.standardOutput = stdout
    try p.run()
    running = p
    return p
}

func run(_ command: [String]) throws {
    let p = try start(command)
    p.waitUntilExit()
    if p.terminationStatus != 0 { throw fail("\(command[0]) failed") }
}

func output(of command: [String]) throws -> String {
    let pipe = Pipe()
    let p = try start(command, stdout: pipe)
    let text = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
    p.waitUntilExit()
    if p.terminationStatus != 0 { throw fail("\(command[0]) failed") }
    return text
}

func isInstalled(_ tool: String) -> Bool {
    (environment["PATH"] ?? "").split(separator: ":").contains { files.isExecutableFile(atPath: "\($0)/\(tool)") }
}

// ---------- the card ----------

/// Where cards are mounted: every FAT or exFAT volume
func cards() throws -> [String] {
    try output(of: ["mount"]).matches(of: #/ on (/.+?) \((msdos|exfat)/#).map { String($0.1) }
}

func findCard(_ given: String?) throws -> String {
    if let given {
        if !isFolder(given) { throw fail("no such folder: \(given)") }
        return given
    }
    let found = try cards().filter { $0.hasPrefix("/Volumes/") }
    if found.isEmpty { throw fail("no microSD card found. Put it in the Mac, or pass --card /Volumes/NAME") }
    if found.count > 1 { throw fail("more than one card: pass --card, one of: " + found.joined(separator: ", ")) }
    return found[0]
}

/// The card's cluster size in bytes, or nil when it cannot be told
func clusterSize(_ card: String) throws -> Int? {
    if let given = environment["TOOVII_CLUSTER"] { return Int(given) }
    let real = URL(fileURLWithPath: card).resolvingSymlinksInPath().path
    guard try cards().contains(where: { real == $0 || real.hasPrefix($0 + "/") }) else { return nil }
    var info = statvfs()
    return statvfs(real, &info) == 0 ? Int(info.f_frsize) : nil
}

// ---------- the player's file ----------

func u32(_ d: [UInt8], _ at: Int) -> UInt32 { (0..<4).reduce(0) { $0 | UInt32(d[at + $1]) << (8 * UInt32($1)) } }
func u16(_ d: [UInt8], _ at: Int) -> Int { Int(d[at]) | Int(d[at + 1]) << 8 }

/// The version of a TOOVII.BIN, or nil when it is not a good one (struct bin_hdr in player/toovii.h)
func playerVersion(_ path: String) -> UInt32? {
    guard let data = files.contents(atPath: path).map({ [UInt8]($0) }), data.count >= 32 else { return nil }
    let size = u32(data, 12)
    let sum = data[32...].reduce(UInt32(2_166_136_261)) { ($0 ^ UInt32($1)) &* 16_777_619 }
    guard u32(data, 0) == 0x4E42_5654, Int(size) == data.count - 32, size == ~u32(data, 24), sum == u32(data, 16) else { return nil }
    return u32(data, 28)
}

func install(_ source: String, on card: String) throws -> String {
    let target = join(card, playerFile)
    guard let new = playerVersion(source), let data = files.contents(atPath: source) else {
        throw fail("\(source) is not there or not a good \(playerFile): build it with player/build.sh")
    }
    let old = playerVersion(target)
    try data.write(to: URL(fileURLWithPath: target + ".part"))
    try move(target + ".part", to: target)
    if playerVersion(target) != new { throw fail("\(playerFile) did not copy to the card intact") }
    return "put the player on the card (\(playerFile) version \(new)\(old.map { ", was \($0)" } ?? ""))"
}

/// Puts the player on the card when it has none or an older one. Returns what there is to say.
func installIfNewer(_ source: String, on card: String) throws -> String? {
    let old = playerVersion(join(card, playerFile))
    guard let new = playerVersion(source) else {
        return old != nil ? nil : "the card has no \(playerFile) yet: build it (player/build.sh), then run toovii-add --install"
    }
    return old.map { $0 >= new } == true ? nil : try install(source, on: card)
}

// ---------- files too big to hold in memory ----------

/// What a run that ends early, with an error or Control-C, must not leave behind
var leftovers: Set<String> = []

func move(_ from: String, to: String) throws {
    if rename(from, to) != 0 { throw fail("could not write \(to): \(String(cString: strerror(errno)))") }
}

func open(_ path: String, _ mode: String) throws -> UnsafeMutablePointer<FILE> {
    guard let f = fopen(path, mode) else { throw fail("could not open \(path): \(String(cString: strerror(errno)))") }
    return f
}

func read(_ f: UnsafeMutablePointer<FILE>, _ count: Int) -> [UInt8] {
    [UInt8](unsafeUninitializedCapacity: count) { $1 = fread($0.baseAddress, 1, count, f) }
}

func write(_ bytes: [UInt8], _ f: UnsafeMutablePointer<FILE>) throws {
    if fwrite(bytes, 1, bytes.count, f) != bytes.count { throw fail("could not write: \(String(cString: strerror(errno)))") }
}

/// Copies this many bytes; returns how many were not there
func copy(_ count: Int, from: UnsafeMutablePointer<FILE>, to: UnsafeMutablePointer<FILE>) throws -> Int {
    var left = count
    while left > 0 {
        let bytes = read(from, min(left, 1 << 20))
        if bytes.isEmpty { break }
        try write(bytes, to)
        left -= bytes.count
    }
    return left
}

func sizeOf(_ path: String) -> Int {
    var info = stat()
    return stat(path, &info) == 0 ? Int(info.st_size) : 0
}

// ---------- the .tvv file ----------

struct Header {
    var fpsMilli = 0, frames = 0, frameStart = 512, audioStart = 0, audioSize = 0, durationMs = 0
    var part = 0, parts = 0            // which part of how many; 0, 0: a whole video
    var title = ""

    /// nil when the file is not a .tvv
    init?(of path: String) {
        guard let f = fopen(path, "rb") else { return nil }
        defer { fclose(f) }
        let d = read(f, 128)
        guard d.count == 128, u32(d, 0) == magic else { return nil }
        let n = (0..<10).map { Int(u32(d, 8 + 4 * $0)) }
        (fpsMilli, frames, frameStart, audioStart, audioSize, durationMs) = (n[0], n[1], n[2], n[4], n[5], n[8])
        (part, parts) = (u16(d, 48), u16(d, 50))
    }

    init(fpsMilli: Int, frames: Int, sound: Int, part: Int, parts: Int, title: String) {
        (self.fpsMilli, self.frames, self.part, self.parts, self.title) = (fpsMilli, frames, part, parts, title)
        audioStart = sound > 0 ? (frameStart + frames * frameBytes + 511) / 512 * 512 : 0
        audioSize = sound
        durationMs = max(frames * 1_000_000 / fpsMilli, sound / mp3Bytes * mp3Micros / 1000)
    }

    var bytes: [UInt8] {
        func le(_ v: Int, _ size: Int) -> [UInt8] { (0..<size).map { UInt8(truncatingIfNeeded: v >> (8 * $0)) } }
        var d = le(Int(magic), 4) + le(W, 2) + le(H, 2)
        for v in [fpsMilli, frames, frameStart, frameBytes, audioStart, audioSize, mp3Bytes, mp3Micros, durationMs, audioDelayMs] {
            d += le(v, 4)
        }
        d += le(part, 2) + le(parts, 2) + [UInt8](repeating: 0, count: 12)
        d += title.unicodeScalars.prefix(63).map { $0.value < 256 ? UInt8($0.value) : UInt8(ascii: "?") }
        return d + [UInt8](repeating: 0, count: 512 - d.count)
    }
}

/// True for a video the player can read
func isVideo(_ path: String) -> Bool { (Header(of: path)?.frames ?? 0) > 0 }

/// True when the player's list shows all of the name (wrap in player.c)
func isShownWhole(_ name: String) -> Bool {
    var rest = Array(name.unicodeScalars)[...]
    for _ in 0..<listLines {
        var cut = min(rest.count, listChars)
        if rest.count > listChars {
            let line = rest.prefix(listChars + 1)
            if let space = line.lastIndex(of: " "), space > rest.startIndex { cut = space - rest.startIndex }
        }
        rest = rest.dropFirst(cut).drop { $0 == " " }
        if rest.isEmpty { return true }
    }
    return false
}

/// A part's name: the video's, cut if need be, then which part (from 0)
func partName(_ stem: String, _ part: Int, of parts: Int) -> String {
    if parts == 1 { return stem }
    let tail = " (Part \(part + 1))"
    var u = stem.unicodeScalars
    while String(u).utf16.count + tail.utf16.count > nameMax || !isShownWhole(trimEnd(String(u)) + tail) { u.removeLast() }
    return trimEnd(String(u)) + tail
}

/// True when the video is on the card in parts, all of them
func partsAreThere(_ first: String) -> Bool {
    guard let h = Header(of: first) else { return false }
    if h.parts == 0 { return true }     // made before parts were counted
    let end = " (Part 1).tvv"
    let stem = String(first.dropLast(end.count))
    let folder = String(stem[..<(stem.lastIndex(of: "/") ?? stem.startIndex)])
    return h.part == 1 && (0..<h.parts).allSatisfy { isVideo(join(folder, partName(baseName(stem), $0, of: h.parts) + ".tvv")) }
}

// ---------- converting ----------

/// The ffmpeg filter that makes a picture the screen's size: filling it, with
/// what does not fit cut off equally on both sides, or whole, with black bars
func pictureFilter(fit: Bool) -> String {
    fit ? "scale=\(W):\(H):force_original_aspect_ratio=decrease:flags=lanczos,pad=\(W):\(H):(ow-iw)/2:(oh-ih)/2:black"
        : "scale=\(W):\(H):force_original_aspect_ratio=increase:flags=lanczos,crop=\(W):\(H)"
}

/// Checks that the MP3 is the fixed 384-byte frames the player seeks in
func mp3Frames(_ file: String) throws -> [UInt8] {
    var data = [UInt8](files.contents(atPath: file) ?? Data())
    if data.starts(with: Array("ID3".utf8)) {
        data.removeFirst(10 + data[6..<10].reduce(0) { $0 << 7 | Int($1) })
    }
    data.removeLast(data.count % mp3Bytes)
    for i in stride(from: 0, to: data.count, by: mp3Bytes) {
        // MPEG1 layer III, 128 kbit/s, 48 kHz, no padding
        if data[i] != 0xFF || data[i + 1] & 0xFE != 0xFA || data[i + 2] & 0xFE != 0x94 {
            throw fail("MP3 frame \(i / mp3Bytes) is not 128 kbit/s 48 kHz CBR")
        }
    }
    return data
}

/// The picture inside the black bars of a .tvv, from frames all through it
func pictureInside(_ f: UnsafeMutablePointer<FILE>, _ h: Header) -> (x: Int, y: Int, w: Int, h: Int) {
    var rows = [Int](repeating: 0, count: H), columns = [Int](repeating: 0, count: W)
    for k in 1..<24 {
        fseeko(f, off_t(h.frameStart + h.frames * k / 24 * frameBytes), SEEK_SET)
        let frame = read(f, frameBytes)
        if frame.count < frameBytes { break }
        for i in 0..<W * H {
            let v = Int(frame[2 * i]) << 8 | Int(frame[2 * i + 1])
            // brighter than nearly black in any of red, green, blue
            if v >> 11 > 2 || v >> 5 & 63 > 5 || v & 31 > 2 {
                rows[i / W] += 1
                columns[i % W] += 1
            }
        }
    }
    guard let top = rows.firstIndex(where: { $0 > 20 }), let bottom = rows.lastIndex(where: { $0 > 20 }),
          let left = columns.firstIndex(where: { $0 > 20 }), let right = columns.lastIndex(where: { $0 > 20 })
    else { return (0, 0, W, H) }
    return (left, top, right - left + 1, bottom - top + 1)
}

/// A .tvv made again to fill the screen: its picture without the bars,
/// enlarged. Softer than converting the original. Returns its fps and sound.
func remake(_ source: String, to raw: String, fit: Bool) throws -> (fpsMilli: Int, sound: [UInt8]) {
    guard let h = Header(of: source), h.frames > 0 else { throw fail("not a video of the player's: \(source)") }
    // a copy that stopped would become a shorter video with nothing said
    let needed = max(h.frameStart + h.frames * frameBytes, h.audioStart > 0 ? h.audioStart + h.audioSize : 0)
    if sizeOf(source) < needed { throw fail("cut short (\(sizeOf(source)) bytes, its header says \(needed)): \(source)") }
    let f = try open(source, "rb")
    defer { fclose(f) }
    let inside = pictureInside(f, h)
    let pipe = Pipe()
    let p = try start(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pixel_format", "rgb565be",
                       "-video_size", "\(W)x\(H)", "-framerate", "\(h.fpsMilli)/1000", "-i", "-",
                       "-vf", "crop=\(inside.w):\(inside.h):\(inside.x):\(inside.y),\(pictureFilter(fit: fit)),format=rgb565be",
                       "-f", "rawvideo", "-pix_fmt", "rgb565be", raw], stdin: pipe)
    if let to = fdopen(dup(pipe.fileHandleForWriting.fileDescriptor), "wb") {
        fseeko(f, off_t(h.frameStart), SEEK_SET)
        _ = try? copy(h.frames * frameBytes, from: f, to: to)    // if ffmpeg stops, its exit code says so
        fclose(to)
    }
    try? pipe.fileHandleForWriting.close()
    p.waitUntilExit()
    if p.terminationStatus != 0 { throw fail("ffmpeg could not make the picture again: \(source)") }
    if h.audioStart == 0 { return (h.fpsMilli, []) }
    fseeko(f, off_t(h.audioStart), SEEK_SET)
    return (h.fpsMilli, read(f, h.audioSize))
}

struct Options { var fps = "12", loud = false, fit = false, again = false }

/// Writes <stem>.tvv, or "<stem> (Part 1).tvv" and so on for a video too long
/// for one file, and returns their headers
func convert(_ source: String, to wholeFolder: String, partsTo partsFolder: String, stem: String, _ options: Options) throws -> [Header] {
    let temp = join(environment["TOOVII_TMP"] ?? files.temporaryDirectory.path, "toovii-add-\(UUID().uuidString)")
    leftovers.insert(temp)
    defer { cleanUp() }
    try files.createDirectory(atPath: temp, withIntermediateDirectories: true)
    let raw = join(temp, "v.raw"), mp3 = join(temp, "a.mp3")

    var fpsMilli: Int, audio: [UInt8] = []
    if splitType(source).type == "tvv" {
        (fpsMilli, audio) = try remake(source, to: raw, fit: options.fit)
    } else {
        guard let fps = Double(options.fps), fps > 0 else { throw fail("--fps takes a number") }
        fpsMilli = Int((fps * 1000).rounded(.toNearestOrEven))
        try run(["ffmpeg", "-v", "error", "-y", "-i", source, "-map", "0:v:0",
                 "-vf", "\(pictureFilter(fit: options.fit)),fps=\(options.fps),format=rgb565be",
                 "-f", "rawvideo", "-pix_fmt", "rgb565be", raw])
        if try output(of: ["ffprobe", "-v", "error", "-select_streams", "a", "-show_entries", "stream=codec_type",
                           "-of", "csv=p=0", source]).contains("audio") {
            // quiet, even sound: the speaker is close to you and small
            try run(["ffmpeg", "-v", "error", "-y", "-i", source, "-map", "0:a:0", "-vn"]
                + (options.loud ? [] : ["-af", "loudnorm=I=-24:TP=-3:LRA=11"])
                + ["-ac", "2", "-ar", "48000", "-c:a", "libmp3lame", "-b:a", "128k", "-reservoir", "0",
                   "-write_xing", "0", "-id3v2_version", "0", "-f", "mp3", mp3])
            audio = try mp3Frames(mp3)
        }
    }
    let total = sizeOf(raw) / frameBytes, audioFrames = audio.count / mp3Bytes
    if total == 0 { throw fail("no video frames in \(source)") }

    // as few parts as keep each under maxBytes, all about as long
    let most = (maxBytes - 2048) / (frameBytes + (audio.count + total - 1) / total)
    if most < 1 { throw fail("TOOVII_MAX_BYTES is too small for one frame") }
    let parts = (total + most - 1) / most, length = (total + parts - 1) / parts

    // every part is written under another name and gets its own only when all
    // are whole, the first part last: a conversion that is stopped leaves
    // nothing that looks like the video, or like its start
    let folder = parts > 1 ? partsFolder : wholeFolder
    try files.createDirectory(atPath: folder, withIntermediateDirectories: true)
    for old in try files.contentsOfDirectory(atPath: folder) where old.hasPrefix(".toovii-") && old.hasSuffix(".part") {
        try files.removeItem(atPath: join(folder, old))
    }
    let from = try open(raw, "rb")
    defer { fclose(from) }
    var made: [(header: Header, temporary: String, final: String)] = []
    for k in 0..<parts {
        let first = k * length, frames = min(length, total - first), last = k + 1 == parts
        // the sound of these frames, in whole MP3 frames; the last part takes what is left
        func mp3Frame(at frame: Int) -> Int { min(audioFrames, frame * 1_000_000_000 / fpsMilli / mp3Micros) }
        let sound = Array(audio[mp3Frame(at: first) * mp3Bytes..<(last ? audioFrames : mp3Frame(at: first + frames)) * mp3Bytes])
        let name = partName(stem, k, of: parts)
        let header = Header(fpsMilli: fpsMilli, frames: frames, sound: sound.count,
                            part: parts > 1 ? k + 1 : 0, parts: parts > 1 ? parts : 0, title: name)
        if header.audioStart + sound.count > 0x7FFF_FFFF { throw fail("\(name) would be over 2 GiB") }
        let temporary = join(folder, ".toovii-\(getpid())-\(k + 1).part")
        leftovers.insert(temporary)
        made.append((header, temporary, join(folder, name + ".tvv")))
        let to = try open(temporary, "wb")
        do {
            defer { fclose(to) }
            try write(header.bytes, to)
            if try copy(frames * frameBytes, from: from, to: to) > 0 { throw fail("the converted video is shorter than it was") }
            if !sound.isEmpty {
                let gap = header.audioStart - header.frameStart - frames * frameBytes
                try write([UInt8](repeating: 0, count: gap) + sound, to)
            }
            if fflush(to) != 0 { throw fail("could not write \(name): \(String(cString: strerror(errno)))") }
        }
    }
    if environment["TOOVII_STOP_BEFORE_NAMES"] != nil { _exit(3) }      // for the tests: as if stopped here
    // a first part from before would say "all here" while the others are being replaced
    if parts > 1 { try? files.removeItem(atPath: made[0].final) }
    for part in made.reversed() { try move(part.temporary, to: part.final) }
    return made.map(\.header)
}

func cleanUp() {
    for path in leftovers { try? files.removeItem(atPath: path) }
    leftovers = []
}

// ---------- the whole of it ----------

func add(_ job: Job, to videos: String, _ options: Options) throws {
    let stem = cardName(splitType(baseName(job.source)).stem)
    let show = job.show.map(cardName)
    let folder = show.map { join(videos, $0) } ?? videos
    // the parts of a video that is no show's are a show of their own, so the
    // player goes from one to the next
    let partsFolder = show == nil ? join(folder, stem) : folder
    let whole = join(folder, stem + ".tvv")
    func part(_ k: Int) -> String { join(partsFolder, partName(stem, k, of: 2) + ".tvv") }
    if !options.again && (isVideo(whole) || partsAreThere(part(0))) {
        print("already there: \(show.map { $0 + "/" } ?? "")\(stem)")
        return
    }
    print("converting \(job.source) ...")
    let made = try convert(job.source, to: folder, partsTo: partsFolder, stem: stem, options)
    if made.count > 1 {
        print("too long for one file on the speaker (2 GiB): in \(made.count) parts")
        try? files.removeItem(atPath: whole)       // the whole of it, from before: the player would not play it
    } else {
        // it was in parts before (another --fps): they are not this video any more
        var k = 0
        while files.fileExists(atPath: part(k)) {
            try files.removeItem(atPath: part(k))
            k += 1
        }
    }
    for h in made {
        // macOS writes a "._name" beside files on FAT cards: clutter
        try? files.removeItem(atPath: join(made.count > 1 ? partsFolder : folder, "._\(h.title).tvv"))
        let place = show.map { $0 + "/" } ?? (made.count > 1 ? stem + "/" : "")
        print("added \(place)\(h.title): \(h.frames) frames, "
            + String(format: "%d:%02d", h.durationMs / 60000, h.durationMs / 1000 % 60) + (h.audioSize > 0 ? "" : ", no sound"))
    }
}

func list(_ card: String) {
    let videos = join(card, "VIDEOS")
    var shows: [String: [(name: String, path: String)]] = [:]
    for path in filesUnder(videos) where splitType(baseName(path)).type == "tvv" {
        let inside = path.dropFirst(videos.count + 1).split(separator: "/")
        let name = splitType(baseName(path)).stem
        shows[inside.count > 1 ? String(inside[0]) : name, default: []].append((name, path))
    }
    let count = shows.values.reduce(0) { $0 + $1.count }
    print("\n\(card): \(count) video\(count == 1 ? "" : "s") in \(shows.count) show\(shows.count == 1 ? "" : "s"); "
        + (playerVersion(join(card, playerFile)).map { "player version \($0)" } ?? "NO PLAYER (\(playerFile)): run toovii-add --install"))
    for show in shows.keys.sorted(by: inOrder) {
        print("  \(show)")
        for video in shows[show]!.sorted(by: { inOrder($0.name, $1.name) }) {
            print("      \(video.name)\(isVideo(video.path) ? "" : "   (not a video the player can read)")")
        }
    }
}

func main() throws {
    var items: [String] = [], options = Options()
    var card: String?, show: String?, listing = false, player: String?
    let program = (Bundle.main.executableURL ?? URL(fileURLWithPath: CommandLine.arguments[0])).resolvingSymlinksInPath()
    let builtPlayer = program.deletingLastPathComponent().appendingPathComponent("../player/out/\(playerFile)").standardizedFileURL.path

    var rest = CommandLine.arguments.dropFirst()
    while let argument = rest.popFirst() {
        func value() throws -> String {
            guard let v = rest.popFirst() else { throw fail("\(argument) needs a value") }
            return v
        }
        switch argument {
        case "--card": card = try value()
        case "--show": show = try value()
        case "--fps": options.fps = try value()
        case "--loud": options.loud = true
        case "--fit": options.fit = true
        case "--again": options.again = true
        case "--list": listing = true
        case "--install": player = rest.first.map { $0.hasPrefix("-") } == false ? rest.popFirst() : builtPlayer
        case _ where argument.hasPrefix("-"): throw fail("unknown option \(argument)")
        default: items.append(argument)
        }
    }
    if items.isEmpty && !listing && player == nil {
        print("usage: toovii-add FOLDER-OR-VIDEO ... [--show NAME] [--card /Volumes/NAME] [--fps 12] [--loud] [--fit] [--again]\n"
            + "       toovii-add --list\n       toovii-add --install [\(playerFile)]")
        return
    }
    let jobs = try plan(items, show: show)
    if !jobs.isEmpty && !(isInstalled("ffmpeg") && isInstalled("ffprobe")) { throw fail("needs ffmpeg: brew install ffmpeg") }
    let target = try findCard(card)
    if !jobs.isEmpty, let cluster = try clusterSize(target), cluster < minCluster {
        print("note: this card has \(cluster / 1024) KB clusters. With less than 16 KB the speaker may take so long to find\n"
            + "      its place near the end of a long video that it restarts. Erasing the card with 16 KB\n"
            + "      clusters or larger avoids it (in Terminal: newfs_msdos -F 32 -c 32 on the card's disk).")
    }
    if let player {
        print(try install(player, on: target))
    } else if !jobs.isEmpty, let note = try installIfNewer(builtPlayer, on: target) {
        print(note)
    }
    for job in jobs { try add(job, to: join(target, "VIDEOS"), options) }
    if listing || !jobs.isEmpty { list(target) }
    if !jobs.isEmpty || player != nil { print("\nEject the card in Finder before taking it out.") }
}

setvbuf(stdout, nil, _IOLBF, 0)
signal(SIGPIPE, SIG_IGN)
signal(SIGINT, SIG_IGN)
let interrupt = DispatchSource.makeSignalSource(signal: SIGINT, queue: .global())
interrupt.setEventHandler {
    if running?.isRunning == true { running?.terminate() }
    cleanUp()
    _exit(130)
}
interrupt.resume()
do {
    try main()
} catch {
    cleanUp()
    fputs("toovii-add: \((error as? Failure)?.message ?? error.localizedDescription)\n", stderr)
    exit(1)
}
