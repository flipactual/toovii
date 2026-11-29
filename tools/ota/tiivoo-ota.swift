// tiivoo-ota: push a firmware .ufw to a Divoom Tiivoo-2 over Bluetooth Classic (RFCOMM ch 1),
// using the stock firmware's own app-update protocol (opcodes 0x98 metadata, 0x99 data).
//
// Traced in stock firmware v316086 (see findings/05-bluetooth-update.md):
//   0x98 args: [type=0][version u32 LE][size u32 LE][byte-sum u32 LE]
//        reply 04 98 55 00 00 <start u16 LE> = ready; 00 02 = version not newer than 316086; 00 01 = too big
//   0x99 args: [chunk index u16 LE][256 bytes]
//        reply 04 99 55 00 01 = written + byte-sum OK, device reboots into the update
//              04 99 55 00 02 = failed;  00 00 <idx u16> = resend from idx;  0x48 = stop
// The device saves the file as storage/sd0/C/update.ufw and installs it on the next boot.
//
// Usage:
//   tiivoo-ota <MAC> probe                 sends 0x98 with version 316086 (must be refused); writes nothing
//   tiivoo-ota <MAC> version               reads the installed version without writing: announces sizes over
//                                          the 5 MB limit, so the device answers 00 01 (gate passed, too big)
//                                          or 00 02 (version not newer) and never opens the update file
//   tiivoo-ota <MAC> flash <file.ufw> <version> --yes
import Foundation
import IOBluetooth

let logPath = "/tmp/tiivoo-ota.log"
FileManager.default.createFile(atPath: logPath, contents: nil)
let logFH = FileHandle(forWritingAtPath: logPath)
let t0 = Date()
func log(_ s: String) {
    let line = String(format: "[%7.1fs] ", Date().timeIntervalSince(t0)) + s + "\n"
    FileHandle.standardOutput.write(Data(line.utf8))
    logFH?.write(Data(line.utf8))
}
func hex(_ b: [UInt8]) -> String { b.map { String(format: "%02x", $0) }.joined(separator: " ") }
func le16(_ v: Int) -> [UInt8] { [UInt8(v & 0xff), UInt8((v >> 8) & 0xff)] }
func le32(_ v: UInt32) -> [UInt8] { (0..<4).map { UInt8((v >> (8 * $0)) & 0xff) } }

func frame(_ op: UInt8, _ args: [UInt8]) -> [UInt8] {
    let n = args.count + 3
    let body: [UInt8] = le16(n) + [op] + args
    let sum = body.reduce(0) { $0 + Int($1) }
    return [0x01] + body + le16(sum & 0xffff) + [0x02]
}

// ---- receive side: split 01 <len> ... 02 frames, keep (opcode, data after 0x55) ----
var rxBuf: [UInt8] = []
var rxQueue: [(UInt8, [UInt8])] = []
final class Delegate: NSObject, IOBluetoothRFCOMMChannelDelegate {
    @objc func rfcommChannelData(_ ch: IOBluetoothRFCOMMChannel!, data: UnsafeMutableRawPointer!, length: Int) {
        rxBuf += Array(UnsafeBufferPointer(start: data.assumingMemoryBound(to: UInt8.self), count: length))
        while true {
            guard let i = rxBuf.firstIndex(of: 0x01) else { rxBuf.removeAll(); return }
            rxBuf.removeFirst(i)
            if rxBuf.count < 3 { return }
            let n = Int(rxBuf[1]) | Int(rxBuf[2]) << 8
            if rxBuf.count < n + 4 { return }
            let fr = Array(rxBuf[0..<(n + 4)]); rxBuf.removeFirst(n + 4)
            guard fr.last == 0x02, fr.count >= 8 else { log("rx ? \(hex(fr))"); continue }
            // 01 len len 04 <op> 55 <data...> csum csum 02
            let op = fr[3] == 0x04 ? fr[4] : fr[3]
            let data = fr[3] == 0x04 && fr[5] == 0x55 ? Array(fr[6..<(fr.count - 3)]) : Array(fr[4..<(fr.count - 3)])
            if op != 0x99 || data.first != 0x00 || data.count < 2 || data[1] != 0x00 { log("rx op=0x\(String(op, radix: 16)) \(hex(data))") }
            rxQueue.append((op, data))
        }
    }
    @objc func rfcommChannelClosed(_ ch: IOBluetoothRFCOMMChannel!) { log("channel closed by device") }
}

func pump(_ seconds: Double) { RunLoop.current.run(until: Date().addingTimeInterval(seconds)) }
func waitFor(_ ops: Set<UInt8>, _ timeout: Double) -> (UInt8, [UInt8])? {
    let end = Date().addingTimeInterval(timeout)
    while Date() < end {
        if let i = rxQueue.firstIndex(where: { ops.contains($0.0) }) { return rxQueue.remove(at: i) }
        pump(0.02)
    }
    return nil
}

// ---- args ----
let a = CommandLine.arguments
func usage() -> Never {
    log("usage: tiivoo-ota <MAC> probe | tiivoo-ota <MAC> flash <file.ufw> <version> --yes"); exit(64)
}
guard a.count >= 3 else { usage() }
let mode = a[2]
let INSTALLED: UInt32 = 316086
var image: [UInt8] = []
var version: UInt32 = INSTALLED
if mode == "flash" {
    guard a.count == 6, a[5] == "--yes", let v = UInt32(a[4]) else { usage() }
    guard let d = FileManager.default.contents(atPath: a[3]) else { log("cannot read \(a[3])"); exit(66) }
    image = Array(d); version = v
    guard version > INSTALLED, version / 1000 == 316 else { log("version must be 316087..316999"); exit(65) }
    guard image.count > 0, image.count <= 0x500000 else { log("file size out of range"); exit(65) }
} else if mode != "probe" && mode != "version" { usage() }

// ---- connect ----
guard let dev = IOBluetoothDevice(addressString: a[1]) else { log("bad MAC"); exit(2) }
let delegate = Delegate()
var chan: IOBluetoothRFCOMMChannel?
let r = dev.openRFCOMMChannelSync(&chan, withChannelID: 1, delegate: delegate)
guard r == kIOReturnSuccess, let ch = chan else {
    log("could not open RFCOMM channel 1 (0x\(String(r, radix: 16))). Pair the speaker first and close the Divoom app.")
    exit(3)
}
log("connected, MTU \(ch.getMTU())")
pump(1.0); rxQueue.removeAll()

func send(_ f: [UInt8]) -> Bool {
    var m = f
    let mtu = Int(ch.getMTU())
    var off = 0
    while off < m.count {
        let n = min(mtu, m.count - off)
        let res = m.withUnsafeMutableBufferPointer { ch.writeSync($0.baseAddress! + off, length: UInt16(n)) }
        if res != kIOReturnSuccess { log("write failed 0x\(String(res, radix: 16))"); return false }
        off += n
    }
    return true
}

// 0x98 with size > 0x500000: device checks version, mallocs, then refuses the size. Never opens the file.
// Returns true if the version passed the gate (00 01), false if refused (00 02), nil if no reply.
func gateTest(_ v: UInt32) -> Bool? {
    rxQueue.removeAll()
    let f = frame(0x98, [0x00] + le32(v) + le32(0x500001) + le32(0))
    log("tx 0x98 v\(v) size 0x500001: \(hex(f))")
    guard send(f), let r = waitFor([0x98], 10) else { return nil }
    log("rx 0x98 \(hex(r.1))")
    pump(1.0); rxQueue.removeAll()   // drain the parser's trailing 00 01
    return r.1.count >= 2 && r.1[1] == 0x01
}
if mode == "version" {
    guard let top = gateTest(316999) else { log("no reply; nothing written"); ch.close(); exit(5) }
    if !top { log("RESULT: even 316999 refused with 00 02 -> device out of memory (busy?), not a version issue. Nothing written."); ch.close(); exit(8) }
    guard let first = gateTest(316087) else { log("no reply; nothing written"); ch.close(); exit(5) }
    if first { log("RESULT: 316087 passes the gate now -> installed is 316086; the earlier refusal was the device being busy (out of memory). Nothing written."); ch.close(); exit(0) }
    var lo: UInt32 = 316087, hi: UInt32 = 316999   // lo refused, hi accepted
    while hi - lo > 1 {
        let mid = (lo + hi) / 2
        guard let ok = gateTest(mid) else { log("no reply; nothing written"); ch.close(); exit(5) }
        if ok { hi = mid } else { lo = mid }
    }
    log("RESULT: installed firmware version is \(lo) (newer than our stock file 316086). Nothing written.")
    ch.close(); exit(0)
}

let size = UInt32(image.count)
let bsum = image.reduce(UInt32(0)) { $0 &+ UInt32($1) }
let meta = frame(0x98, [0x00] + le32(version) + le32(mode == "probe" ? 1 : size) + le32(mode == "probe" ? 0 : bsum))
log("tx 0x98 \(hex(meta))")
guard send(meta) else { exit(4) }
guard let reply98 = waitFor([0x98], 10) else { log("no 0x98 reply; nothing was written"); exit(5) }
let rep = reply98.1

if mode == "probe" {
    if rep.count >= 2 && rep[1] == 0x02 {
        log("PROBE OK: device refused version \(INSTALLED) as expected (00 02). Protocol confirmed, nothing written.")
        ch.close(); exit(0)
    }
    log("PROBE: unexpected reply \(hex(rep)). Nothing written."); ch.close(); exit(6)
}

guard rep.count >= 2, rep[1] == 0x00 else { log("device not ready (\(hex(rep))); nothing written"); ch.close(); exit(7) }
var idx = rep.count >= 4 ? Int(rep[2]) | Int(rep[3]) << 8 : 0
let nchunks = (image.count + 255) / 256
let padded = image + [UInt8](repeating: 0, count: nchunks * 256 - image.count)
log("ready at chunk \(idx); sending \(nchunks) chunks, \(image.count) bytes, byte-sum 0x\(String(bsum, radix: 16)). Keep the speaker on USB power.")
let delay = Double(ProcessInfo.processInfo.environment["OTA_CHUNK_MS"] ?? "20")! / 1000
var result: Bool? = nil
var lastLog = Date()
while result == nil {
    if idx < nchunks {
        guard send(frame(0x99, le16(idx) + Array(padded[(idx * 256)..<((idx + 1) * 256)]))) else { result = false; break }
        idx += 1
        if Date().timeIntervalSince(lastLog) > 5 || idx == nchunks {
            log(String(format: "chunk %d/%d (%.1f%%)", idx, nchunks, Double(idx) * 100 / Double(nchunks))); lastLog = Date()
        }
        pump(delay)
    } else if let m = waitFor([0x99, 0x48, 0x30], 180) {
        rxQueue.insert(m, at: 0)
    } else {
        log("no answer 180 s after the last chunk"); result = false
    }
    while let m = rxQueue.first {
        rxQueue.removeFirst()
        let (op, d) = m
        if op == 0x48 || op == 0x30 { log("device sent stop (0x\(String(op, radix: 16)))"); result = false; break }
        guard op == 0x99, d.count >= 2 else { continue }
        if d[1] == 0x01 { log("DEVICE: file complete and byte-sum OK. It reboots into the update now."); result = true; break }
        if d[1] == 0x02 { log("DEVICE: update failed"); result = false; break }
        if d[1] == 0x00, d.count >= 4 { idx = Int(d[2]) | Int(d[3]) << 8; log("device asks to resend from chunk \(idx)") }
    }
}
ch.close()
exit(result == true ? 0 : 8)
