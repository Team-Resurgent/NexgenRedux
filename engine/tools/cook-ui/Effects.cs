namespace NexgenCook;

// What an XM's effects do, said plainly (a MOD's are the first sixteen of them): the one in a cell, its volume column,
// and all of them, for a key beside the pattern. Those the engine's player leaves out say so.
public static class Effects
{
    // Each effect: how it is written, its name, and what it does.
    public static readonly (string Written, string Name, string Does)[] All =
    [
        ("0xy", "Arpeggio", "the note, then x semitones up, then y, in turn each tick: a chord from one channel"),
        ("1xx", "Slide up", "the pitch up by xx each tick after the first"),
        ("2xx", "Slide down", "the pitch down by xx each tick after the first"),
        ("3xx", "Slide to note", "from the note playing to this row's, xx each tick; 00 goes on as before"),
        ("4xy", "Vibrato", "the pitch wobbles, x fast and y deep; 0 keeps what it was"),
        ("5xy", "Slide to note and volume", "goes on sliding to the note, and the volume slides as Axy"),
        ("6xy", "Vibrato and volume", "goes on with the vibrato, and the volume slides as Axy"),
        ("7xy", "Tremolo", "the volume wobbles, x fast and y deep"),
        ("8xx", "Pan", "00 left, 80 the middle, FF right"),
        ("9xx", "Sample offset", "the note starts xx × 256 bytes into the sample"),
        ("Axy", "Volume slide", "up by x each tick, or down by y; one of them 0"),
        ("Bxx", "Jump", "on to order xx after this row"),
        ("Cxx", "Volume", "xx, from 00 to 40 (64)"),
        ("Dxy", "Pattern break", "on to the next order after this row, at row xy (in tens and ones)"),
        ("E1x", "Fine slide up", "the pitch up by x, once"),
        ("E2x", "Fine slide down", "the pitch down by x, once"),
        ("E3x", "Glissando", "E31: slides to a note go in semitones; E30 smoothly"),
        ("E4x", "Vibrato's wave", "0 smooth, 1 a ramp down, 2 square, 3 at random; 4 more and a note doesn't start it again"),
        ("E5x", "Finetune", "this row's note in eighths of a semitone: 1 to 7 up, 8 to F down (F one eighth)"),
        ("E6x", "Pattern loop", "E60 marks where; E6x goes back there x times"),
        ("E7x", "Tremolo's wave", "as E4x, for the tremolo"),
        ("E8x", "Pan, roughly", "0 left, 8 about the middle, F right"),
        ("E9x", "Retrigger", "the note again every x ticks"),
        ("EAx", "Fine volume up", "the volume up by x, once"),
        ("EBx", "Fine volume down", "the volume down by x, once"),
        ("ECx", "Note cut", "silent after x ticks"),
        ("EDx", "Note delay", "the note starts x ticks into the row"),
        ("EEx", "Pattern delay", "the row held for x rows' time, its notes not played again"),
        ("Fxx", "Speed or tempo", "01 to 1F: ticks a row (6 as most songs have it); 20 to FF: beats a minute (125)"),
        ("E0x, EFx", "Others", "the Amiga's filter and invert loop: not played by the engine, as by few players"),
        ("Gxx", "Global volume", "every channel's loudness: 00 to 40 (64)"),
        ("Hxy", "Global volume slide", "up by x each tick, or down by y"),
        ("Kxx", "Key off", "the note let go after xx ticks, as === does"),
        ("Lxx", "Envelope position", "the instrument's envelope from tick xx"),
        ("Pxy", "Pan slide", "right by x each tick, or left by y"),
        ("Rxy", "Retrigger, louder or softer", "the note again every y ticks, its volume changed by x (1 to 5 softer, 9 to D louder)"),
        ("Txy", "Tremor", "on for x+1 ticks, off for y+1, over and over"),
        ("X1x, X2x", "Extra fine slide", "the pitch up (X1) or down (X2) by a quarter of a fine slide, once"),
        ("v00-v64", "Volume column: loudness", "the note's volume, 0 to 64"),
        ("d, c / b, a", "Volume column: slides", "down or up by x each tick; b and a once, finely"),
        ("u, h", "Volume column: vibrato", "its speed, its depth"),
        ("p, l, r", "Volume column: pan", "set (0 left, F right), or slide left or right"),
        ("g", "Volume column: slide to note", "as 3xx, x × 16 a tick"),
    ];

    // The effect in a cell, said; "" if there is none.
    public static string Say(int effect, int param)
    {
        if (effect == 0 && param == 0) return "";
        int x = param >> 4, y = param & 15;
        string does = effect switch
        {
            0x0 => $"arpeggio: the note, {x} semitones up, {y} up, in turn",
            0x1 => param == 0 ? "slide up, as fast as before" : $"slide up by {param} a tick",
            0x2 => param == 0 ? "slide down, as fast as before" : $"slide down by {param} a tick",
            0x3 => param == 0 ? "slide on to the note, as fast as before" : $"slide to the note, {param} a tick",
            0x4 => $"vibrato, speed {x}, depth {y}" + (param == 0 ? ", as before" : ""),
            0x5 => "slide on to the note, and " + Slide(x, y),
            0x6 => "vibrato on, and " + Slide(x, y),
            0x7 => $"tremolo, speed {x}, depth {y}",
            0x8 => param == 0x80 ? "pan to the middle" : param < 0x80 ? $"pan left ({param} of 255)" : $"pan right ({param} of 255)",
            0x9 => $"start {param * 256} bytes into the sample",
            0xA => Slide(x, y),
            0xB => $"jump to order {param} after this row",
            0xC => $"volume {Math.Min(param, 64)} of 64",
            0xD => $"on to the next order after this row, at row {x * 10 + y}",
            0xE => x switch
            {
                0x1 => $"fine slide up by {y}",
                0x2 => $"fine slide down by {y}",
                0x3 => y == 0 ? "slides to notes go smoothly" : "slides to notes go in semitones",
                0x4 => "the vibrato's wave " + Shape(y),
                0x5 => $"this note's finetune {(y > 7 ? y - 16 : y):+0;-0;0} eighths of a semitone",
                0x7 => "the tremolo's wave " + Shape(y),
                0x8 => y == 8 ? "pan to about the middle" : y < 8 ? $"pan left ({y} of 15)" : $"pan right ({y} of 15)",
                0x6 => y == 0 ? "the place a pattern loop goes back to" : $"back to the loop's start, {y} time{(y == 1 ? "" : "s")}",
                0x9 => $"the note again every {y} ticks",
                0xA => $"volume up by {y}, once",
                0xB => $"volume down by {y}, once",
                0xC => $"silent after {y} ticks",
                0xD => $"the note starts {y} ticks into the row",
                0xE => $"the row held for {y} rows more",
                _ => "an Amiga effect the engine doesn't play",
            },
            0xF => param == 0 ? "speed 0: nothing, as ProTracker has it" : param < 0x20 ? $"speed: {param} ticks a row" : $"tempo: {param} beats a minute",
            16 => $"global volume {Math.Min(param, 64)} of 64",
            17 => x > 0 ? $"global volume up by {x} a tick" : $"global volume down by {y} a tick",
            20 => $"the note let go after {param} ticks",
            21 => $"the envelope from tick {param}",
            25 => x > 0 ? $"pan right by {x} a tick" : $"pan left by {y} a tick",
            27 => $"the note again every {y} ticks, its volume " + (x switch { 0 or 8 => "as it is", < 8 => "softer", _ => "louder" }),
            29 => $"on {x + 1} ticks, off {y + 1}, over and over",
            33 => x == 1 ? $"extra fine slide up by {y}" : x == 2 ? $"extra fine slide down by {y}" : "",
            _ => "an effect the engine doesn't play",
        };
        return $"{PatternView.EffectLetter(effect)}{param:X2}: {does}";
    }

    // The volume column, said; "" if it has nothing.
    public static string SayVolume(int v)
    {
        int x = v & 15;
        return v switch
        {
            0 => "",
            >= 0x10 and <= 0x50 => $"volume {v - 0x10} of 64",
            _ => (v >> 4) switch
            {
                0x6 => $"volume down by {x} a tick",
                0x7 => $"volume up by {x} a tick",
                0x8 => $"volume down by {x}, once",
                0x9 => $"volume up by {x}, once",
                0xA => $"vibrato speed {x}",
                0xB => $"vibrato depth {x}",
                0xC => $"pan {x} of 15",
                0xD => $"pan left by {x} a tick",
                0xE => $"pan right by {x} a tick",
                0xF => $"slide to the note, {x * 16} a tick",
                _ => "",
            },
        };
    }

    static string Shape(int y) => (y & 3) switch { 0 => "smooth", 1 => "a ramp down", 2 => "square", _ => "at random" } + ((y & 4) != 0 ? ", not started again by notes" : "");

    static string Slide(int x, int y) => x > 0 ? $"volume up by {x} a tick" : y > 0 ? $"volume down by {y} a tick" : "volume slide, as before";
}
