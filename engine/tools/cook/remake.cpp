// cook music remake: a sample made again, cleaner. One that holds a note is heard for its pitch and for how loud each
// of its harmonics is, through time, and played again from those at a higher rate: its noise and the steps of its few
// bits gone, its loop a whole number of its waves, and, if asked, harmonics above what its old rate could hold, falling
// away as its own do. One that doesn't hold a note (a drum, a noise, speech) is only brought to the higher rate, smoothly.
#include "audio/audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

int musicRemake(int argc, char** argv);

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    // A point turning round a circle: where a harmonic is in its wave, and how far it has to go.
    struct Turn
    {
        double re = 0, im = 0;
        static Turn at(double angle) { return { cos(angle), sin(angle) }; }
        Turn operator*(const Turn& o) const { return { re * o.re - im * o.im, re * o.im + im * o.re }; }
        double length() const { return sqrt(re * re + im * im); }
        void steady()
        {
            const double l = length();
            if (l > 0) { re /= l; im /= l; }
        }
    };

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook music --help says what can be asked.\n", why.c_str());
        return 2;
    }

    unsigned le(const std::vector<unsigned char>& b, size_t at, int bytes)
    {
        unsigned v = 0;
        for (int i = 0; i < bytes; i++)
        {
            v |= static_cast<unsigned>(b[at + i]) << (8 * i);
        }
        return v;
    }

    // A WAV's sound, its channels as one, -1 to 1; PCM of 8, 16, 24 or 32 bits, or 32-bit float.
    bool readWav(const std::string& path, std::vector<double>& out, int& rate, std::string& why)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        if (!in)
        {
            why = "can't read " + path;
            return false;
        }
        std::vector<unsigned char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (b.size() < 12 || memcmp(b.data(), "RIFF", 4) || memcmp(b.data() + 8, "WAVE", 4))
        {
            why = path + " isn't a WAV";
            return false;
        }
        int format = 0, channels = 0, bits = 0;
        rate = 0;
        for (size_t at = 12; at + 8 <= b.size();)
        {
            const unsigned size = le(b, at + 4, 4);
            const size_t body = at + 8;
            const size_t end = std::min(b.size(), body + size);
            if (!memcmp(b.data() + at, "fmt ", 4) && size >= 16)
            {
                format = static_cast<int>(le(b, body, 2));
                channels = static_cast<int>(le(b, body + 2, 2));
                rate = static_cast<int>(le(b, body + 4, 4));
                bits = static_cast<int>(le(b, body + 14, 2));
                if (format == 0xFFFE && size >= 26)
                {
                    format = static_cast<int>(le(b, body + 24, 2));
                }
            }
            else if (!memcmp(b.data() + at, "data", 4))
            {
                if (channels < 1 || rate < 1000 || !((format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (format == 3 && bits == 32)))
                {
                    why = path + ": only PCM WAVs of 8 to 32 bits, or 32-bit float, can be read";
                    return false;
                }
                const int step = bits / 8 * channels;
                for (size_t f = body; f + step <= end; f += step)
                {
                    double sum = 0;
                    for (int c = 0; c < channels; c++)
                    {
                        const size_t s = f + static_cast<size_t>(c) * (bits / 8);
                        double v;
                        if (format == 3)
                        {
                            float x;
                            memcpy(&x, b.data() + s, 4);
                            v = x;
                        }
                        else if (bits == 8)
                        {
                            v = (b[s] - 128) / 128.0;
                        }
                        else
                        {
                            const unsigned raw = le(b, s, bits / 8);
                            const int shift = 32 - bits;
                            v = static_cast<int>(raw << shift) / 2147483648.0;
                        }
                        sum += v;
                    }
                    out.push_back(sum / channels);
                }
                return !out.empty() || (why = path + " has no sound in it", false);
            }
            at = body + size + (size & 1);
        }
        why = path + " has no sound in it";
        return false;
    }

    bool writeWav(const std::string& path, const std::vector<double>& x, int rate, double scale)
    {
        std::string b = "RIFF";
        auto put = [&](unsigned v, int bytes) { for (int k = 0; k < bytes; k++) b += static_cast<char>((v >> (8 * k)) & 0xff); };
        const unsigned data = static_cast<unsigned>(x.size() * 2);
        put(36 + data, 4);
        b += "WAVEfmt ";
        put(16, 4);
        put(1, 2);
        put(1, 2);
        put(static_cast<unsigned>(rate), 4);
        put(static_cast<unsigned>(rate) * 2, 4);
        put(2, 2);
        put(16, 2);
        b += "data";
        put(data, 4);
        for (double v : x)
        {
            const double s = std::clamp(v * scale, -1.0, 1.0) * 32767.0;
            put(static_cast<unsigned>(static_cast<int>(lround(s)) & 0xffff), 2);
        }
        std::ofstream out(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
        return out.write(b.data(), static_cast<std::streamsize>(b.size())) && out.flush();
    }

    // The note in some sound, by YIN: its frequency, and how clearly it is one (1 entirely, 0 not at all).
    double pitchOf(const double* x, int n, int rate, double& clarity)
    {
        clarity = 0;
        const int most = std::min(n / 2, rate / 25);
        const int least = std::max(2, rate / 3000);
        if (most <= least + 2)
        {
            return 0;
        }
        const int width = n - most;
        std::vector<double> d(static_cast<size_t>(most) + 1, 0.0), cm(static_cast<size_t>(most) + 1, 1.0);
        for (int tau = 1; tau <= most; tau++)
        {
            double s = 0;
            for (int j = 0; j < width; j++)
            {
                const double e = x[j] - x[j + tau];
                s += e * e;
            }
            d[tau] = s;
        }
        double running = 0;
        for (int tau = 1; tau <= most; tau++)
        {
            running += d[tau];
            cm[tau] = running > 0 ? d[tau] * tau / running : 1;
        }
        int best = -1;
        for (int tau = least; tau < most; tau++)
        {
            if (cm[tau] < 0.15)
            {
                while (tau + 1 < most && cm[tau + 1] < cm[tau])
                {
                    tau++;
                }
                best = tau;
                break;
            }
        }
        if (best < 0)
        {
            best = least;
            for (int tau = least; tau < most; tau++)
            {
                if (cm[tau] < cm[best]) best = tau;
            }
        }
        double t = best;
        if (best > 1 && best < most)
        {
            const double a = cm[best - 1], b = cm[best], c = cm[best + 1];
            const double den = a - 2 * b + c;
            if (den > 0)
            {
                t += 0.5 * (a - c) / den;
            }
        }
        clarity = 1 - std::min(1.0, cm[best]);
        return rate / t;
    }

    // How loud, and where in its wave, harmonic k of f0 is in x[from, from + width), a Hann window over it, the times
    // counted from `zero`.
    void harmonics(const std::vector<double>& x, long from, int width, long zero, double f0, int rate, int count, std::vector<double>& amp, std::vector<double>& phase)
    {
        amp.assign(static_cast<size_t>(count), 0.0);
        phase.assign(static_cast<size_t>(count), 0.0);
        std::vector<double> w(static_cast<size_t>(width));
        double wsum = 0;
        for (int i = 0; i < width; i++)
        {
            const long at = from + i;
            const bool inside = at >= 0 && at < static_cast<long>(x.size());
            w[static_cast<size_t>(i)] = inside ? 0.5 - 0.5 * cos(2 * kPi * (i + 0.5) / width) : 0.0;
            wsum += w[static_cast<size_t>(i)];
        }
        if (wsum <= 0)
        {
            return;
        }
        for (int k = 1; k <= count; k++)
        {
            const double omega = 2 * kPi * k * f0 / rate;
            Turn sum;
            const Turn turn = Turn::at(-omega);
            Turn at = Turn::at(-omega * static_cast<double>(from - zero));
            for (int i = 0; i < width; i++)
            {
                const long n = from + i;
                if (n >= 0 && n < static_cast<long>(x.size()))
                {
                    const double v = w[static_cast<size_t>(i)] * x[static_cast<size_t>(n)];
                    sum.re += v * at.re;
                    sum.im += v * at.im;
                }
                at = at * turn;
                if ((i & 255) == 255)
                {
                    at.steady();
                }
            }
            amp[static_cast<size_t>(k - 1)] = 2 * sum.length() / wsum;
            phase[static_cast<size_t>(k - 1)] = atan2(sum.im, sum.re);
        }
    }

    // Its shape: how it begins (faded in over so long), how fast it dies away after its loudest (as it does, times
    // decay), and how it ends (as it is, faded out, or cut where it is all but silent, and faded). Where it loops,
    // only up to the loop: the loop goes round as it is.
    void shape(std::vector<double>& y, int rate, long loopStart, long loopLength, double attackMs, double decay, const std::string& end)
    {
        const long n = static_cast<long>(y.size());
        if (n == 0) return;
        const long hold = loopLength > 0 ? loopStart : n;
        const long win = std::max(1L, static_cast<long>(rate / 100));
        auto envelope = [&]()
        {
            std::vector<double> e(static_cast<size_t>(n / win + 1), 0.0);
            for (long i = 0; i < n; i++) e[static_cast<size_t>(i / win)] += y[static_cast<size_t>(i)] * y[static_cast<size_t>(i)];
            for (double& v : e) v = sqrt(v / win);
            return e;
        };
        std::vector<double> env = envelope();
        const long holdWin = std::max(1L, hold / win);
        long top = 0;
        for (long w = 0; w < std::min(holdWin, static_cast<long>(env.size())); w++)
            if (env[static_cast<size_t>(w)] > env[static_cast<size_t>(top)]) top = w;
        const double loudest = env[static_cast<size_t>(top)];
        if (loudest <= 0) return;

        if (decay != 1 && hold > (top + 1) * win)
        {
            // How fast it dies away now, in decibels a second: a line through its loudness after its loudest.
            double sx = 0, sy = 0, sxx = 0, sxy = 0, k = 0;
            for (long w = top; w < holdWin && w < static_cast<long>(env.size()); w++)
            {
                const double v = env[static_cast<size_t>(w)];
                if (v < loudest * 0.01) break;
                const double t = (w - top) * win / static_cast<double>(rate), db = 20 * log10(v / loudest);
                sx += t; sy += db; sxx += t * t; sxy += t * db; k++;
            }
            double slope = k >= 3 && k * sxx - sx * sx > 1e-12 ? (k * sxy - sx * sy) / (k * sxx - sx * sx) : 0;
            if (slope > -6) slope = -20;   // one that holds: as if it died away gently
            const long from = top * win;
            double held = 1;
            for (long i = from; i < n; i++)
            {
                if (i < hold)
                {
                    const double db = std::clamp((decay - 1) * slope * (i - from) / rate, -120.0, 24.0);
                    held = pow(10, db / 20);
                }
                y[static_cast<size_t>(i)] *= held;
            }
        }
        if (attackMs > 0 && hold > 0)
        {
            const long rise = std::min(hold, static_cast<long>(rate * attackMs / 1000));
            for (long i = 0; i < rise; i++)
            {
                const double s = sin(0.5 * kPi * i / rise);
                y[static_cast<size_t>(i)] *= s * s;
            }
        }
        if (loopLength == 0 && end != "keep")
        {
            long last = n;
            if (end == "trim")
            {
                // Where it is all but silent from: 48 dB under its loudest, after its loudest, a little left after.
                env = envelope();
                long w = static_cast<long>(env.size()) - 1;
                while (w > top && env[static_cast<size_t>(w)] < loudest * 0.004) w--;
                last = std::min(n, (w + 1) * win + rate / 50);
                y.resize(static_cast<size_t>(last));
            }
            const long fade = end == "trim" ? std::min(last, static_cast<long>(rate / 50)) : std::min(last / 4, static_cast<long>(rate / 2));
            for (long i = 0; i < fade; i++)
            {
                const double c = cos(0.5 * kPi * (i + 1) / fade);
                y[static_cast<size_t>(last - fade + i)] *= c * c;
            }
        }
    }

    // Brought to another rate, smoothly: a windowed sinc, nothing above what the lower of the two rates can hold.
    std::vector<double> resample(const std::vector<double>& x, int from, int to)
    {
        const double ratio = static_cast<double>(to) / from;
        const size_t n = static_cast<size_t>(floor(x.size() * ratio));
        const double cutoff = 0.95 * std::min(1.0, ratio);   // of the input's Nyquist
        const int taps = 24;
        std::vector<double> y(n);
        for (size_t i = 0; i < n; i++)
        {
            const double centre = i / ratio;
            const long first = static_cast<long>(floor(centre)) - taps + 1;
            double sum = 0, weights = 0;
            for (long j = first; j < first + 2 * taps; j++)
            {
                const double t = centre - j;
                const double sinc = fabs(t) < 1e-9 ? 1.0 : sin(kPi * t * cutoff) / (kPi * t * cutoff);
                const double win = 0.42 + 0.5 * cos(kPi * t / taps) + 0.08 * cos(2 * kPi * t / taps);
                if (fabs(t) >= taps) continue;
                const double wgt = sinc * win;
                weights += wgt;
                if (j >= 0 && j < static_cast<long>(x.size())) sum += wgt * x[static_cast<size_t>(j)];
            }
            y[i] = weights != 0 ? sum / weights : 0;
        }
        return y;
    }
}

int musicRemake(int argc, char** argv)
{
    std::string from, to;
    int newRate = 0;
    long loopStart = 0, loopLength = 0;
    double bright = 0.3;
    std::string as = "auto";   // or note, or smooth: what it is made as, whatever it seems
    double attackMs = 0, decay = 1;
    std::string end = "keep";
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--rate" && i + 1 < argc)
        {
            newRate = atoi(argv[++i]);
            if (newRate < 4000 || newRate > 96000) return wrong("--rate wants 4000 to 96000");
        }
        else if (a == "--loop" && i + 1 < argc)
        {
            if (sscanf(argv[++i], "%ld,%ld", &loopStart, &loopLength) != 2 || loopStart < 0 || loopLength < 0) return wrong("--loop wants START,LENGTH");
        }
        else if (a == "--attack" && i + 1 < argc)
        {
            attackMs = atof(argv[++i]);
            if (attackMs < 0 || attackMs > 2000) return wrong("--attack wants 0 to 2000 milliseconds");
        }
        else if (a == "--decay" && i + 1 < argc)
        {
            decay = atof(argv[++i]);
            if (decay < 0.25 || decay > 4) return wrong("--decay wants 0.25 to 4");
        }
        else if (a == "--end" && i + 1 < argc)
        {
            end = argv[++i];
            if (end != "keep" && end != "fade" && end != "trim") return wrong("--end wants keep, fade or trim");
        }
        else if (a == "--as" && i + 1 < argc)
        {
            as = argv[++i];
            if (as != "auto" && as != "note" && as != "smooth") return wrong("--as wants auto, note or smooth");
        }
        else if (a == "--bright" && i + 1 < argc)
        {
            bright = atof(argv[++i]);
            if (bright < 0 || bright > 1) return wrong("--bright wants 0 to 1");
        }
        else if (a.size() > 1 && a[0] == '-') return wrong(a + " isn't an option");
        else if (from.empty()) from = a;
        else if (to.empty()) to = a;
        else return wrong("\"" + a + "\" is one too many");
    }
    if (from.empty() || to.empty()) return wrong("say the WAV to re-make, and the WAV to write");

    std::vector<double> x;
    int rate = 0;
    std::string why;
    if (!readWav(from, x, rate, why))
    {
        fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }
    const long n = static_cast<long>(x.size());
    if (loopStart >= n || loopLength < 16 || loopStart + loopLength > n) loopStart = loopLength = 0;
    if (newRate == 0) newRate = std::max(rate, std::min(44100, rate * 4));
    double peak = 0, mean = 0;
    for (double v : x)
    {
        peak = std::max(peak, fabs(v));
        mean += v;
    }
    mean /= n;
    for (double& v : x) v -= mean;

    // The note: in the loop, as it is held, round and round; otherwise past the first tenth, where it has begun.
    std::vector<double> steady;
    if (loopLength > 0)
    {
        while (static_cast<long>(steady.size()) < std::max(4096L, loopLength * 2)) steady.insert(steady.end(), x.begin() + loopStart, x.begin() + loopStart + loopLength);
    }
    else
    {
        const long start = n / 10;
        steady.assign(x.begin() + start, x.begin() + std::min(n, start + 4096));
    }
    double clarity = 0;
    double f0 = steady.size() >= 64 ? pitchOf(steady.data(), static_cast<int>(steady.size()), rate, clarity) : 0;
    // Held steady: the same note at other places in it, give or take a little.
    bool steadyPitch = true;
    if (f0 > 0 && loopLength == 0 && n >= 4096 * 2)
    {
        for (int part = 1; part <= 3; part++)
        {
            const long at = n / 10 + (n * 8 / 10 - 2048) * part / 4;
            double c = 0;
            const double f = pitchOf(x.data() + at, 2048, rate, c);
            if (c > 0.6 && fabs(f / f0 - 1) > 0.04) steadyPitch = false;
        }
    }
    // A loop that is a whole number of the note's waves: the note exactly that.
    if (f0 > 0 && loopLength > 0)
    {
        const long waves = std::max(1L, lround(loopLength * f0 / rate));
        const double snapped = rate * static_cast<double>(waves) / loopLength;
        if (fabs(snapped / f0 - 1) < 0.03) f0 = snapped;
    }
    // The note found more exactly, without a loop to say: where its first harmonics, together, are loudest.
    if (f0 > 40 && f0 < rate / 4.0 && loopLength == 0)
    {
        const int width = static_cast<int>(steady.size());
        const int few = std::max(1, std::min(16, static_cast<int>(floor(0.48 * rate / f0))));
        auto loud = [&](double f)
        {
            std::vector<double> a, p;
            harmonics(steady, 0, width, 0, f, rate, few, a, p);
            double s = 0;
            for (double v : a) s += v * v;
            return s;
        };
        double best = f0;
        for (double span : { 0.03, 0.002 })
        {
            const double around = best;
            double most = -1;
            for (int i = -30; i <= 30; i++)
            {
                const double f = around * (1 + span * i / 30);
                const double s = loud(f);
                if (s > most)
                {
                    most = s;
                    best = f;
                }
            }
        }
        f0 = best;
    }
    // How much of it its harmonics are: near all of it for a note, little for a noise, whatever pitch was found in it.
    double explained = 0;
    if (f0 > 40 && f0 < rate / 4.0)
    {
        const int width = loopLength > 0 ? static_cast<int>(steady.size() / loopLength * loopLength) : static_cast<int>(steady.size());
        std::vector<double> a, p;
        harmonics(steady, 0, width, 0, f0, rate, static_cast<int>(floor(0.48 * rate / f0)), a, p);
        double all = 0, w = 0, held = 0;
        for (int i = 0; i < width; i++)
        {
            const double h = 0.5 - 0.5 * cos(2 * kPi * (i + 0.5) / width);
            all += h * steady[static_cast<size_t>(i)] * steady[static_cast<size_t>(i)];
            w += h;
        }
        for (double v : a) held += v * v / 2;
        explained = all > 0 ? held / (all / w) : 0;
    }
    const bool found = f0 > 20 && f0 < rate / 4.0;
    const bool pitched = as == "note" ? found : as == "smooth" ? false : found && clarity > 0.8 && steadyPitch && explained > 0.75;
    const double times = static_cast<double>(newRate) / rate;

    if (!pitched)
    {
        // Brought to the higher rate, and that is all.
        std::vector<double> y = resample(x, rate, newRate);
        const long ls = lround(loopStart * times), ll = std::min(lround(loopLength * times), static_cast<long>(y.size()) - std::min(lround(loopStart * times), static_cast<long>(y.size())));
        shape(y, newRate, ll ? ls : 0, ll, attackMs, decay, end);
        double most = 0;
        for (double v : y) most = std::max(most, fabs(v));
        if (!writeWav(to, y, newRate, most > 1 ? 1 / most : 1.0))
        {
            fprintf(stderr, "cannot write %s\n", to.c_str());
            return 1;
        }
        printf("{\"kind\":\"%s\",\"harmonic\":%.2f,\"rate\":%d,\"length\":%zu,\"loopStart\":%ld,\"loopLength\":%ld}\n", clarity > 0.8 && !steadyPitch ? "changing" : "unpitched", std::min(1.0, explained), newRate, y.size(), ll ? ls : 0, ll);
        return 0;
    }

    const double period = rate / f0;
    // As many as the old rate held, and the new one can: none above what it is made at.
    const int measured = std::max(1, static_cast<int>(floor(std::min(0.48 * rate, 0.47 * newRate) / f0)));
    const int most = std::max(measured, static_cast<int>(floor(0.45 * newRate / f0)));
    const int added = bright > 0 ? most - measured : 0;
    const int count = measured + added;

    // Through time: each harmonic's loudness, a window of four waves every wave or so.
    const int width = std::max(32, static_cast<int>(ceil(period * 4)));
    const long hop = std::max(std::max(1L, lround(period)), n / 4000);
    const long attackEnd = loopLength > 0 ? loopStart : n;
    std::vector<double> centres;
    std::vector<std::vector<double>> amps;
    std::vector<double> amp, phase, loudest(static_cast<size_t>(measured), 0.0);
    double loudestAll = -1;
    for (long c = 0; c <= attackEnd + hop; c += hop)
    {
        harmonics(x, c - width / 2, width, 0, f0, rate, measured, amp, phase);
        double all = 0;
        for (double a : amp) all += a * a;
        if (all > loudestAll)
        {
            loudestAll = all;
            loudest = phase;
        }
        centres.push_back(static_cast<double>(c));
        amps.push_back(amp);
    }
    // Smoothed a little: the measure wavers more than the sound does.
    for (size_t f = 1; f + 1 < amps.size(); f++)
    {
        for (int k = 0; k < measured; k++)
        {
            amps[f][static_cast<size_t>(k)] = (amps[f - 1][static_cast<size_t>(k)] + 2 * amps[f][static_cast<size_t>(k)] + amps[f + 1][static_cast<size_t>(k)]) / 4;
        }
    }
    // The loop, as it is held.
    std::vector<double> loopAmp, loopPhase;
    if (loopLength > 0)
    {
        const long whole = static_cast<long>(steady.size()) / loopLength * loopLength;
        harmonics(steady, 0, static_cast<int>(whole), 0, f0, rate, measured, loopAmp, loopPhase);
    }
    const std::vector<double>& phases = loopLength > 0 ? loopPhase : loudest;

    // Above what the old rate held: falling away as its own top harmonics do, and faster.
    double slope = -1.5;
    {
        double sx = 0, sy = 0, sxx = 0, sxy = 0, k = 0;
        const std::vector<double>& look = loopLength > 0 ? loopAmp : amps[amps.size() / 2];
        for (int h = std::max(1, measured / 2); h <= measured; h++)
        {
            const double a = look[static_cast<size_t>(h - 1)];
            if (a <= 1e-6) continue;
            const double lx = log2(static_cast<double>(h)), ly = log2(a);
            sx += lx; sy += ly; sxx += lx * lx; sxy += lx * ly; k++;
        }
        if (k >= 3 && sxx * k - sx * sx > 1e-9) slope = (k * sxy - sx * sy) / (k * sxx - sx * sx);
    }
    const double falls = std::min(slope, -1.5) - 1.5;
    auto top = [&](const std::vector<double>& a)
    {
        const int from = std::max(0, measured - 3);
        double s = 0;
        for (int k = from; k < measured; k++) s += a[static_cast<size_t>(k)];
        return s / (measured - from);
    };
    std::vector<double> extra(static_cast<size_t>(added));
    for (int e = 0; e < added; e++)
    {
        const int k = measured + 1 + e;
        extra[static_cast<size_t>(e)] = bright * pow(static_cast<double>(k) / measured, falls);
    }

    // The loop at the new rate: a whole number of the note's waves, the note moved by less than a cent to fit.
    long newLoopStart = 0, newLoopLength = 0;
    double f = f0;
    if (loopLength > 0)
    {
        newLoopStart = lround(loopStart * times);
        const double wave = newRate / f0;
        double bestCents = 1e9;
        long bestWaves = 1;
        for (long m = 1; m * wave <= 8192 || m == 1; m++)
        {
            const double len = m * wave;
            const double cents = fabs(1200 * log2(llround(len) / len));
            if (llround(len) >= 64 && cents < bestCents - 1e-9)
            {
                bestCents = cents;
                bestWaves = m;
                if (cents < 0.3) break;
            }
        }
        newLoopLength = static_cast<long>(llround(bestWaves * wave));
        f = newRate * static_cast<double>(bestWaves) / newLoopLength;
    }
    const long length = loopLength > 0 ? newLoopStart + newLoopLength : lround(n * times);
    if (length > 4000000)
    {
        fprintf(stderr, "it would be too long at %d a second\n", newRate);
        return 1;
    }

    // Where each sample made falls among the times measured.
    std::vector<int> frameAt(static_cast<size_t>(length));
    std::vector<float> frameMix(static_cast<size_t>(length));
    const double fade = newRate * 0.03;   // into the loop's loudness, over its last moments before
    for (long t = 0; t < length; t++)
    {
        const double u = t / times;
        const double fi = std::clamp(u / hop, 0.0, static_cast<double>(centres.size() - 1));
        const int i = std::min(static_cast<int>(fi), static_cast<int>(centres.size()) - 2 >= 0 ? static_cast<int>(centres.size()) - 2 : 0);
        frameAt[static_cast<size_t>(t)] = i;
        frameMix[static_cast<size_t>(t)] = static_cast<float>(std::clamp(fi - i, 0.0, 1.0));
    }
    auto toLoop = [&](long t)
    {
        if (loopLength == 0) return 0.0;
        if (t >= newLoopStart) return 1.0;
        const double left = newLoopStart - t;
        return left >= fade ? 0.0 : 1 - left / fade;
    };

    std::vector<double> y(static_cast<size_t>(length), 0.0);
    const size_t frames = amps.size();
    for (int k = 1; k <= count; k++)
    {
        const bool ours = k <= measured;
        const double omega = 2 * kPi * k * f / newRate;
        // Its place in its wave: as the loop has it, from where the loop begins.
        double startPhase = ours ? phases[static_cast<size_t>(k - 1)] : fmod(static_cast<double>(k) * k * 2.39996323, 2 * kPi);
        if (loopLength > 0) startPhase -= omega * newLoopStart;
        const Turn turn = Turn::at(omega);
        Turn at = Turn::at(startPhase);
        const double steadyLoud = loopLength > 0 ? (ours ? loopAmp[static_cast<size_t>(k - 1)] : top(loopAmp) * extra[static_cast<size_t>(k - measured - 1)]) : 0;
        for (long t = 0; t < length; t++)
        {
            double a;
            const double into = toLoop(t);
            if (into >= 1)
            {
                a = steadyLoud;
            }
            else
            {
                const int i = frameAt[static_cast<size_t>(t)];
                const size_t j = std::min(frames - 1, static_cast<size_t>(i) + 1);
                const double m = frameMix[static_cast<size_t>(t)];
                double now;
                if (ours)
                {
                    now = amps[static_cast<size_t>(i)][static_cast<size_t>(k - 1)] * (1 - m) + amps[j][static_cast<size_t>(k - 1)] * m;
                }
                else
                {
                    now = (top(amps[static_cast<size_t>(i)]) * (1 - m) + top(amps[j]) * m) * extra[static_cast<size_t>(k - measured - 1)];
                }
                a = now * (1 - into) + steadyLoud * into;
            }
            y[static_cast<size_t>(t)] += a * at.re;
            at = at * turn;
            if ((t & 1023) == 1023) at.steady();
        }
    }
    shape(y, newRate, newLoopStart, newLoopLength, attackMs, decay, end);
    double made = 0;
    for (double v : y) made = std::max(made, fabs(v));
    if (!writeWav(to, y, newRate, made > 0 ? std::min(1.0, peak) / made : 1.0))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    printf("{\"kind\":\"pitched\",\"harmonic\":%.2f,\"hz\":%.3f,\"rate\":%d,\"length\":%ld,\"loopStart\":%ld,\"loopLength\":%ld,\"harmonics\":%d,\"added\":%d}\n", std::min(1.0, explained), f, newRate, static_cast<long>(y.size()), newLoopStart, newLoopLength, measured, added);
    return 0;
}
