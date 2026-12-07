// Capture DDJ-400 tempo fader (CC 0x00 MSB / 0x20 LSB) with timestamps.
import CoreMIDI
import Foundation
setvbuf(stdout, nil, _IOLBF, 0)
var client = MIDIClientRef(); var port = MIDIPortRef()
let t0 = Date(); var msb = [0, 0]
MIDIClientCreateWithBlock("tempocap" as CFString, &client, nil)
MIDIInputPortCreateWithBlock(client, "in" as CFString, &port) { list, _ in
    var p = list.pointee.packet
    for _ in 0..<list.pointee.numPackets {
        let b = Mirror(reflecting: p.data).children.map { $0.value as! UInt8 }
        var i = 0
        while i + 2 < Int(p.length) {
            let st = b[i], d1 = b[i+1], d2 = b[i+2], ch = Int(st & 0x0F)
            if st & 0xF0 == 0xB0 && ch < 2 && (d1 == 0x00 || d1 == 0x20) {
                let t = String(format: "%.3f", Date().timeIntervalSince(t0))
                if d1 == 0x00 { msb[ch] = Int(d2); print("\(t) deck\(ch+1) MSB \(d2)") }
                else { let full = (msb[ch] << 7) + Int(d2); print("\(t) deck\(ch+1) LSB \(d2) full \(full) rate \(String(format: "%.5f", 1 - Double(full) / 8192))") }
            }
            i += 3
        }
        p = MIDIPacketNext(&p).pointee
    }
}
for i in 0..<MIDIGetNumberOfSources() {
    let s = MIDIGetSource(i); var n: Unmanaged<CFString>?
    MIDIObjectGetStringProperty(s, kMIDIPropertyDisplayName, &n)
    if ((n?.takeRetainedValue() as String?) ?? "").contains("DDJ-400") { MIDIPortConnectSource(port, s, nil); print("listening") }
}
RunLoop.main.run(until: Date().addingTimeInterval(Double(CommandLine.arguments.dropFirst().first ?? "120") ?? 120))
