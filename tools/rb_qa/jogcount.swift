// Listen to the DDJ-400 MIDI output (alongside Mixxx) and print the summed jog
// ticks for every touch of the jog top: "deck N ticks=X".
import CoreMIDI
import Foundation

setvbuf(stdout, nil, _IOLBF, 0)
var client = MIDIClientRef(); var port = MIDIPortRef()
var sums = [0, 0]; var touching = [false, false]
var seg = [0, 0]; var segs: [[Int]] = [[], []]; var last = [Date(), Date()]
MIDIClientCreateWithBlock("jogcount" as CFString, &client, nil)
MIDIInputPortCreateWithBlock(client, "in" as CFString, &port) { list, _ in
    var p = list.pointee.packet
    for _ in 0..<list.pointee.numPackets {
        let bytes = Mirror(reflecting: p.data).children.map { $0.value as! UInt8 }
        var i = 0
        while i + 2 < Int(p.length) {
            let st = bytes[i], d1 = bytes[i+1], d2 = bytes[i+2]
            let ch = Int(st & 0x0F)
            if ch < 2 {
                if st & 0xF0 == 0xB0 && (d1 == 0x22 || d1 == 0x23 || d1 == 0x21) && touching[ch] {
                    let now = Date()
                    // A pause of >250 ms inside one touch starts a new segment.
                    if now.timeIntervalSince(last[ch]) > 0.25 && seg[ch] != 0 { segs[ch].append(seg[ch]); seg[ch] = 0 }
                    last[ch] = now
                    sums[ch] += Int(d2) - 64; seg[ch] += Int(d2) - 64
                } else if st & 0xF0 == 0x90 && d1 == 0x36 {
                    if d2 > 0 { touching[ch] = true; sums[ch] = 0; seg[ch] = 0; segs[ch] = []; last[ch] = Date() }
                    else {
                        touching[ch] = false
                        if seg[ch] != 0 { segs[ch].append(seg[ch]) }
                        print("deck \(ch+1) ticks=\(sums[ch]) segments(pause-split)=\(segs[ch])")
                    }
                }
            }
            i += 3
        }
        p = MIDIPacketNext(&p).pointee
    }
}
for i in 0..<MIDIGetNumberOfSources() {
    let src = MIDIGetSource(i); var name: Unmanaged<CFString>?
    MIDIObjectGetStringProperty(src, kMIDIPropertyDisplayName, &name)
    let n = (name?.takeRetainedValue() as String?) ?? ""
    if n.contains("DDJ-400") { MIDIPortConnectSource(port, src, nil); print("listening: \(n)") }
}
RunLoop.main.run(until: Date().addingTimeInterval(Double(CommandLine.arguments.dropFirst().first ?? "120") ?? 120))
