#pragma once
// Serial transport for the classic STC ISP monitor.
//
// The WinUI build's UartChannel.cpp was pure Win32 (CreateFile/DCB/EscapeComm-
// Function). This port keeps that code for Windows and adds a POSIX termios
// backend for Linux and macOS behind the same IChannel interface, so the
// protocol layer above is unchanged.
//
// Behaviour that must match on all platforms, because the ISP monitor depends
// on it:
//
//   * 8 data bits, one stop bit, parity as requested
//   * no flow control (a hardware handshake would stall the 0x7F spam)
//   * DTR and RTS are driven by the application, not by the driver, so the
//     reset pulse actually toggles the pins
//   * reads never block longer than asked: a zero timeout means "poll"

#include <string>
#include <vector>
#include <cstdint>
#include <memory>

#include "newisp/IChannel.h"

namespace stcisp {

    // Descriptor of a discovered serial port.
    //
    // The three names exist because the operating system does not always know
    // what a port belongs to:
    //
    //   device       the port itself: "COM7" or "/dev/ttyUSB0". Never changes.
    //   displayName  what the user is meant to read. On Windows this is the
    //                name the device reported to the USB stack ("IAS Blaster",
    //                "STC USB Serial"), falling back to the driver's own name
    //                when the device has none, and to the USB product string of
    //                a sibling HID interface when even that is missing (see
    //                RefreshSerialPortIdentity).
    //   portName     the driver's own name, e.g. "USB 串行设备 (COM7)", kept
    //                for diagnostics and for a fallback when nothing better
    //                is known.
    struct SerialPortInfo {
        std::string device;       // "COM7" or "/dev/ttyUSB0"
        std::string displayName;  // human-readable, may equal device
        std::string portName;     // driver-supplied name, may be empty
        uint16_t    vid = 0;      // USB vendor id, 0 when not a USB device
        uint16_t    pid = 0;      // USB product id, 0 when not a USB device
    };

    // Enumerate the serial ports currently present. On Windows this walks the
    // SetupAPI port class; on macOS it asks IOKit; on Linux it scans /dev for
    // the usual tty device names.
    //
    // On Windows, Bluetooth SPP ports (the COM ports Windows creates for every
    // paired Bluetooth device) are left out: a STC board is never reached over
    // one, and they otherwise flood the list. Naming such a port explicitly with
    // --device still opens it, because Open() takes any COM name.
    std::vector<SerialPortInfo> EnumerateSerialPorts();

    // Fill in displayName from the HID side of the same USB device, for ports
    // that have no name of their own.
    //
    // A STC USB-to-serial bridge presents two interfaces on one USB device: a
    // HID interface whose product string is "STC USB Serial", and one or more
    // CDC-ACM ports driven by the generic usbser.sys, whose own name is the
    // localised "USB 串行设备"/"USB Serial Device". The port enumerator already
    // reads the name the device reported to the USB stack, and that one wins:
    // it is what the firmware called the board. This function only fills in the
    // gap when the port reported nothing, so a device is never shown under a
    // name other than its own.
    //
    // called by EnumerateSerialPorts() on platforms where this applies, and
    // exposed so the CLI can redo it after a HID rescan.
    void RefreshSerialPortIdentity(std::vector<SerialPortInfo>& ports);

    class SerialChannel : public IChannel {
    public:
        SerialChannel();
        ~SerialChannel() override;

        SerialChannel(const SerialChannel&) = delete;
        SerialChannel& operator=(const SerialChannel&) = delete;

        bool Open(const std::string& portName, uint32_t baudRate,
                  bool evenParity = true) override;
        void Close() override;
        bool IsOpen() const override;

        bool Reopen(uint32_t baudRate, bool evenParity) override;

        bool SetBaudRate(uint32_t baudRate) override;
        bool SetParity(bool evenParity) override;

        // Drive DTR / RTS directly.
        bool SetDtr(bool asserted) override;
        bool SetRts(bool asserted) override;

        // Reset pulse: assert the pin for holdMs, release it, then wait
        // releaseMs. pin: 0 = DTR, 1 = RTS.
        bool PulseReset(int pin, uint32_t holdMs = 250,
                        uint32_t releaseMs = 30) override;

        bool Write(const std::vector<uint8_t>& data) override;
        std::vector<uint8_t> Read(size_t maxBytes, uint32_t timeoutMs) override;
        void Flush() override;

        ChannelKind Kind() const override { return ChannelKind::Uart; }
        bool EvenParity() const override { return m_evenParity; }
        uint32_t CurrentBaud() const override { return m_currentBaud; }
        const std::string& PortName() const override { return m_portName; }

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
        uint32_t    m_currentBaud = 0;
        bool        m_evenParity = true;
        std::string m_portName;
    };

} // namespace stcisp
