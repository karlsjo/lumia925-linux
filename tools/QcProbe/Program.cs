// QcProbe: read-only probe of a Qualcomm 05C6:9008 device.
// Determines whether the phone is running the boot ROM (PBL, DMSS download protocol)
// or an ARMPRG loader (streaming download protocol). Sends only NOP, Get-RKH and Hello.
// HDLC framing + CRC16 follow WPinternals' QualcommSerial.cs (MIT, Rene Lergner).
using System;
using System.Collections.Generic;
using MadWizard.WinUSBNet;

static class QcProbe
{
    static readonly Guid EmergencyGuid = new("{71DE994D-8B7C-43DB-A27E-2AE7CD579A0C}");

    static ushort Crc16(byte[] data)
    {
        ushort crc = 0xFFFF;
        foreach (byte b in data)
        {
            crc ^= b;
            for (int i = 0; i < 8; i++) crc = (ushort)((crc & 1) != 0 ? (crc >> 1) ^ 0x8408 : crc >> 1);
        }
        return (ushort)(crc ^ 0xFFFF);
    }

    static byte[] Frame(byte[] cmd)
    {
        var o = new List<byte> { 0x7E };
        ushort c = Crc16(cmd);
        var body = new List<byte>(cmd) { (byte)(c & 0xFF), (byte)(c >> 8) };
        foreach (byte b in body) { if (b == 0x7D || b == 0x7E) { o.Add(0x7D); o.Add((byte)(b ^ 0x20)); } else o.Add(b); }
        o.Add(0x7E);
        return o.ToArray();
    }

    static string Hex(byte[] b, int n) => BitConverter.ToString(b, 0, Math.Min(n, b.Length)).Replace("-", " ");

    static byte[] Unframe(byte[] raw, int len, out bool crcOk)
    {
        crcOk = false;
        int s = 0; while (s < len && raw[s] == 0x7E) s++;
        var m = new List<byte>();
        for (int i = s; i < len && raw[i] != 0x7E; i++) m.Add(raw[i] == 0x7D ? (byte)(raw[++i] ^ 0x20) : raw[i]);
        if (m.Count < 3) return m.ToArray();
        byte[] payload = m.GetRange(0, m.Count - 2).ToArray();
        ushort c = Crc16(payload);
        crcOk = (byte)(c & 0xFF) == m[m.Count - 2] && (byte)(c >> 8) == m[m.Count - 1];
        return payload;
    }

    static void Probe(USBDevice dev, string name, byte[] cmd, bool raw = false)
    {
        Console.WriteLine($"--- {name}: skickar {(raw ? "oinramat" : "inramat")} {Hex(cmd, 40)}");
        try
        {
            dev.OutputPipe.Write(raw ? cmd : Frame(cmd));
            byte[] buf = new byte[0x2000];
            int n = dev.InputPipe.Read(buf);
            if (n == 0) { Console.WriteLine("    inget svar (0 byte)"); return; }
            byte[] p = Unframe(buf, n, out bool ok);
            Console.WriteLine($"    rått svar ({n} byte): {Hex(buf, Math.Min(n, 64))}");
            Console.WriteLine($"    avkodat: {Hex(p, 64)}  | CRC {(ok ? "OK" : "FEL")}");
            if (p.Length > 0)
            {
                string meaning = p[0] switch
                {
                    0x02 => cmd[0] == 0x01 ? "Hello-svar (ARMPRG/streaming-loader)" : "ACK",
                    0x03 => "NAK / fel",
                    0x0D => "Felmeddelande",
                    0x18 => "RKH-svar (PBL)",
                    0x0E => "Logg/fel (streaming)",
                    _ => "okänd svarskod 0x" + p[0].ToString("X2")
                };
                Console.WriteLine($"    tolkning: {meaning}");
                if (p[0] == 0x18 && p.Length >= 35) Console.WriteLine($"    RKH: {BitConverter.ToString(p, 3, 32).Replace("-", "")}");
                if (cmd[0] == 0x01) Console.WriteLine($"    text i svaret: {System.Text.Encoding.ASCII.GetString(p).Replace('\0', '.')}");
            }
        }
        catch (Exception ex) { Console.WriteLine($"    undantag: {ex.GetType().Name}: {ex.Message}"); try { dev.InputPipe.Flush(); } catch { } }
    }

    static int Main()
    {
        var devs = USBDevice.GetDevices(EmergencyGuid);
        if (devs.Length == 0) { Console.WriteLine("Ingen 9008-enhet hittades på gränssnitt 71DE994D."); return 1; }
        foreach (var d in devs) Console.WriteLine($"Enhet: {d.DevicePath} | Beskrivning: '{d.DeviceDescription}' | BusName: '{d.BusName}'");
        using var dev = new USBDevice(devs[0].DevicePath);
        dev.InputPipe.Policy.PipeTransferTimeout = 1500;
        dev.OutputPipe.Policy.PipeTransferTimeout = 1500;
        Console.WriteLine($"Produkt (USB-strängdeskriptor läst nu): '{dev.Descriptor.Product}' | Tillverkare: '{dev.Descriptor.Manufacturer}'");

        byte[] hello = {
            0x01, 0x51,0x43,0x4F,0x4D,0x20,0x66,0x61,0x73,0x74,0x20,0x64,0x6F,0x77,0x6E,0x6C,0x6F,
            0x61,0x64,0x20,0x70,0x72,0x6F,0x74,0x6F,0x63,0x6F,0x6C,0x20,0x68,0x6F,0x73,0x74, 0x02, 0x02, 0x01 };
        bool rawOnly = Environment.GetCommandLineArgs().Length > 1 && Environment.GetCommandLineArgs()[1] == "--raw-hello";
        if (!rawOnly)
        {
            Probe(dev, "NOP (PBL/DMSS)", new byte[] { 0x06 });
            Probe(dev, "Get RKH (endast PBL)", new byte[] { 0x18 });
            Probe(dev, "Hello (ARMPRG/streaming)", hello);
        }
        Probe(dev, "Hello som WPinternals skickar det", hello, raw: true);
        return 0;
    }
}
