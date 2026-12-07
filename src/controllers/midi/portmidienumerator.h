#pragma once

#include "controllers/midi/midienumerator.h"

/// This class handles discovery and enumeration of DJ controllers that appear under the PortMIDI cross-platform API.
class PortMidiEnumerator : public MidiEnumerator {
    Q_OBJECT
  public:
    PortMidiEnumerator();
    ~PortMidiEnumerator() override;

    QList<Controller*> queryDevices() override;

    /// Re-initialises PortMidi so that devices added or removed after the
    /// initial enumeration are visible. All PortMidi devices must be closed
    /// before calling this.
    void reinitialize();

  private:
    QList<Controller*> m_devices;
};

// For testing.
bool shouldLinkInputToOutput(const QString& input_name,
        const QString& output_name);
