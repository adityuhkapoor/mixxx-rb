#!/usr/bin/env python3
"""Compile the production phase helper and guard DAT-only PQTZ dispatch."""
from pathlib import Path
import subprocess
import tempfile
import struct
root = Path(__file__).resolve().parents[2]
source = (root / 'src/library/rekordbox/rekordboxfeature.cpp').read_text()
case = source.split('case rekordbox_anlz_t::SECTION_TAGS_BEAT_GRID: {', 1)[1].split('case rekordbox_anlz_t::SECTION_TAGS_CUES:', 1)[0]
assert 'if (!ignoreCues)' not in case, 'DAT-only PQTZ must run with ignoreCues=false'
assert 'alignAnlzDownbeat' in case
with tempfile.TemporaryDirectory() as tmp:
    dat = Path(tmp) / 'ANLZ0000.DAT'
    entries = b''.join(struct.pack('>HHI', beat, 12000, ms)
                       for beat, ms in [(3, 100), (4, 600), (1, 1100), (2, 1600)])
    pq = b'PQTZ' + struct.pack('>IIIII', 24, 24 + len(entries), 0, 0, 4) + entries
    dat.write_bytes(b'PMAI' + struct.pack('>II', 12, 12 + len(pq)) + pq)
    test = Path(tmp) / 'test.cpp' 
    test.write_text('''#include "library/rekordbox/anlzbeatgrid.h"
#include <cassert>
#include <fstream>
#include "rekordbox_anlz.h"
int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    kaitai::kstream stream(&file);
    rekordbox_anlz_t anlz(&stream);
    assert(anlz.sections()->size() == 1);
    auto* section = anlz.sections()->front().get();
    assert(section->fourcc() == rekordbox_anlz_t::SECTION_TAGS_BEAT_GRID);
    auto* grid = static_cast<rekordbox_anlz_t::beat_grid_tag_t*>(section->body());
    assert(grid->beats()->size() == 4);
    std::vector<double> parsed;
    for (const auto& beat : *grid->beats()) parsed.push_back(beat->time() - 26.0);
    mixxx::rekordbox::alignAnlzDownbeat(&parsed, grid->beats()->front()->beat_number());
    assert(parsed[4] == 1074); // PQTZ beat #1, preserving the decoder offset.

    for (int first = 1; first <= 4; ++first) {
        for (bool variable : {false, true}) {
            std::vector<double> p{100, 600, 1100, variable ? 1650.0 : 1600.0};
            const auto original = p;
            mixxx::rekordbox::alignAnlzDownbeat(&p, first);
            assert(p.size() == original.size() + first - 1);
            for (unsigned i = 0; i < original.size(); ++i) {
                assert(p[i + first - 1] == original[i]);
                if ((first + i - 1) % 4 == 0) assert((i + first - 1) % 4 == 0);
            }
            assert(p[0] == 100 - (first - 1) * 500);
        }
    }
    std::vector<double> empty;
    mixxx::rekordbox::alignAnlzDownbeat(&empty, 3);
}''')
    binary = Path(tmp) / 'test'
    subprocess.run(['clang++', '-std=c++17', '-DKS_STR_ENCODING_ICONV',
                    '-I'+str(root/'src'), '-I'+str(root/'lib/kaitai'),
                    '-I'+str(root/'lib/rekordbox-metadata'), str(test),
                    str(root/'lib/rekordbox-metadata/rekordbox_anlz.cpp'),
                    str(root/'lib/kaitai/kaitai/kaitaistream.cpp'),
                    '-liconv', '-lz', '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(dat)], check=True)
print('PASS: DAT-only PQTZ dispatch; phases 1..4, constant/variable tempo, negative preroll and unchanged decoder-offset timestamps')
