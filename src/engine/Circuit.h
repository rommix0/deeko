#pragma once
#include <limits>
#include "Kernels.h"
#include <cstdint>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace deeko {

// The default simulation rate (Tuning::simRate); the engine resamples to the host rate. 96 kHz: by ear the same
// as 192 kHz (A/B, all six voices; bands to 16 kHz within 0.5 dB) at about 70% of the cost.
constexpr double kSimRate = 96000.0;

constexpr double kVt = 0.02585;   // thermal voltage at about 27 C (the junction models; Output's tap model)

// Junction current tolerances (amps): a linearised solve whose every junction current is this close to its
// linearisation needs no second Newton pass. kStrictITol is the solver's own (the reference, the clock and the trigger
// lines); with shortcuts on a circuit may take a looser one (setFastTolerance; the CPU piece, Task 6). kVoiceITol holds
// every struck voice within -65 dB of the strict render; kFreeRunITol is for the free-running ROLLING DRUM and TRIANGLE,
// judged by ear.
constexpr double kStrictITol = 1e-9, kVoiceITol = 1e-8, kFreeRunITol = 1e-6;

// A netlist value with an optional SPICE suffix in any case: f p n u k meg (a bare m is rejected). false if it
// doesn't parse. Netlists and the tools share it.
bool parseValue(const std::string& t, double& v);

// The value of the R, C or L part `name` in a netlist's text, from the line whose first token is name (name a b
// value). false for another kind of element, if there's no such line, or if its value doesn't parse.
bool netlistValue(std::string_view text, std::string_view name, double& v);

// What a setSource / setResistance change is; every caller says, there is no default. Step: an edge or a switch (a
// TTL edge, a select switch, a rail switched on): the next step() solves it as a breakpoint (see Circuit::step);
// held until that step(), so a block that sleeps through it takes it on its first step; reset() clears it. Smooth: a
// sampled signal (the noise line, a voice into Output), a pot, or a NOISE source's band-limited step: no breakpoint.
enum class Change { Step, Smooth };

// Replaces one part's value at load: R ohms, C farads, L henries, Q betaF, D saturation current, INV threshold volts.
struct PartOverride { std::string name; double value; };

// A small modified-nodal-analysis circuit solver for the voicing board's blocks.
// Netlist: one element per line, '*' comment lines, ';' inline comments, SPICE value suffixes
// f p n u k meg (a bare 'm' is rejected: on a schematic "2.2M" means mega, in SPICE it means milli).
//   R<name> a b value            resistor
//   C<name> a b value            capacitor (trapezoidal)
//   L<name> a b value [warp=<Cname>]   inductor (trapezoidal; a short at DC). warp= names the capacitor it rings with:
//                                the simulated inductance is scaled by (f0 / f0')^2 so the LC rings at its drawn f0 despite the
//                                trapezoidal rule (f0' = fs/pi * tan(pi f0 / fs)); values after overrides; value() is unscaled;
//                                an f0 at or above fs/2 fails the load. Below f0 the coil acts as the scaled value
//   D<name> anode cathode [D]    diode (Shockley)
//   Q<name> c b e NPN|PNP [bf=<beta>]   transistor (Ebers-Moll); bf overrides the model's for this one
//   V<name> plus minus volts     DC source; setSource() changes it
//   I<name> a b amps             current source, pushing amps from a through itself into b; setSource() changes it
//   X<name> inp inn out OPAMP    op-amp half: gain a0, one pole at gbw/a0, output held inside [vlo, vhi]
//   .model NPN|PNP|D|OPAMP key=value ...   model parameters (is bf br | is n | a0 gbw vlo vhi)
//   TRIG <name> plus minus idleVolts       CPU trigger line: a V source the block drives (0 V while pulsed)
//   NOISE <name> plus minus                register output: a V source whose steps are band-limited
//   INV <name> in out vdd=<V> [vth=<V>] [rout=<ohms>]   4069 gate: out = vdd while v(in) < vth (default vdd/2),
//                                          else 0, through rout (default 400); the input draws no current
// NOISE steps get a two-sample polyBLEP residual and therefore run one sample late. A step in which an INV
// switches is solved in two parts split at the crossing, so the gate edge is exactly timed.
// Node 0 is ground. Each sample is solved by Newton's method, warm-started from the last.
class Circuit {
public:
    // Parses, applies overrides and builds the solver at sample rate sr. Allocates. On failure returns false and
    // sets *err to "line N: <reason>" (or "override <name>: ...").
    bool load(std::string_view netlist, double sr = kSimRate, const std::vector<PartOverride>& ov = {}, std::string* err = nullptr);
    void reset();                              // DC operating point (capacitors open), then history from it
    void step();                               // one sample
    double v(int node) const { return node > 0 ? x[node - 1] : 0.0; }
    int node(std::string_view name) const;     // -1 if absent
    int source(std::string_view name) const;   // V, I, TRIG or NOISE element; -1 if absent
    // New value (amps for an I source), with what kind of change it is (Change). For a NOISE source, frac (0-1) says
    // the step happened that fraction of a sample before the next step's time; V, I and TRIG sources change at once.
    void setSource(int idx, double volts, Change kind, double frac = 0.0);
    double value(std::string_view part) const; // after overrides; NaN if absent
    int resistor(std::string_view name) const; // -1 if absent
    // A resistor's new value (ohms > 0), from the next step() on, with what kind of change it is. No allocation.
    void setResistance(int idx, double ohms, Change kind);
    double resistance(int idx) const { return res[idx].r; } // the current value
    int sourceCount() const { return (int)src.size(); }
    double sourceValue(int idx) const { return src[idx].v; }
    bool dcConverged() const { return dcOk; }
    long long iterations() const { return nIter; }
    long long capHits() const { return nCap; }
    long long jumpSteps() const { return nJump; }  // jump()'s pseudo-steps so far (tests)
    long long skippedSteps() const { return nSkip; } // steps skipped at a bit-exact fixed point (shortcuts)
    long long factorisations() const { return nFact; } // matrix factorisations (dense or sparse)
    int nodeCount() const { return (int)nodeNames.size(); }
    // true: always the dense solver with partial pivoting (null tests for the sparse one).
    void setReference(bool r) { reference = r; }
    // Tests: the fast (sparse) assembly equals the full one on every planned entry, at the current state.
    bool checkAssembly() const;
    // The planned elimination runs as build-time generated code (Kernels.h) when one matches this plan.
    bool generated() const { return sparseOk && kernel != nullptr && useKernel; }
    void setGenerated(bool on) { useKernel = on; } // tests: false runs the generic planned elimination
    // The CPU piece's speed-ups (spec 2026-12-09-cpu): on by default; off, step() does exactly what it did before them
    // (Machine::setReference, the null tests). Like setGenerated, it survives load().
    void setShortcuts(bool on) { useShortcuts = on; }
    bool shortcuts() const { return useShortcuts; }
    // The junction current tolerance with shortcuts on (amps; default kStrictITol). Like setGenerated, it survives load().
    void setFastTolerance(double amps) { fastITol = amps; }
    double fastTolerance() const { return fastITol; }
    bool hasPlan() const { return sparseOk; }
    uint64_t planSignature() const;            // a hash of the planned elimination's structure
    // C++ source of factor_<id>() and subst_<id>() for this plan (tools/gen_kernels.cpp).
    std::string kernelSource(const std::string& id) const;
    const std::string& nodeName(int n) const { return nodeNames[n]; }

private:
    struct Res { std::string name; int a, b; double r; };
    struct Cap { std::string name; int a, b; double c, geq = 0, v = 0, i = 0; bool diode = false, useBe = false; };   // diode: shares a (non-ground) node with a diode
    // e*: exp(junction voltage / slope) at the last assembly's linearisation point, reused by solve()'s check.
    // k*: a junction voltage solve()'s check evaluated exp() at, and that value (NaN key: none), reused by the next
    // assembly when it linearises at exactly that voltage.
    struct Dio { std::string name; int a, k; double is = 2.5e-9, n = 1.75, vd = 0, isOv = -1, vc = 0, e = 1,
                 kv = std::numeric_limits<double>::quiet_NaN(), ke = 0; };
    struct Bjt { std::string name; int c, b, e; double s; double is = 1e-14, bf = 200, br = 4, vbe = 0, vbc = 0, bfOv = -1, vc = 0, ef = 1, er = 1,
                 kbe = std::numeric_limits<double>::quiet_NaN(), keBe = 0, kbc = std::numeric_limits<double>::quiet_NaN(), keBc = 0; };
    // An I source (amps) has no equation row (row -1).
    struct Src { std::string name; int p, m, row; double v; bool blep = false; double level = 0, corr = 0; bool amps = false; };
    // An inductor's equation row: v(a) - v(b) - req i = rhs; req = 2L/h (trapezoidal) or L/h (backward Euler), 0 at DC.
    struct Ind { std::string name; int a, b, row; double l, req = 0, i = 0, v = 0; std::string warp; double k = 1; int line = 0; };   // k: prewarp factor on l; line: its source line (load's errors)
    struct Inv { std::string name; int in, src; double vdd, vth, vinPrev = 0; bool high = true; };
    struct Amp { std::string name; int inp, inn, out, p, row; double vpLin = 0; };

    int nodeIndex(const std::string& name);    // creates
    bool solve(bool dc, int maxIter);          // Newton; true if converged
    void assemble(bool dc, bool sparse = false);
    bool luSolve();                            // dense, partial pivoting (the reference path and the fallback)
    void buildSparse();                        // plans the sparse elimination once, at load
    bool sparseSolve();                        // the planned elimination; false on a tiny pivot
    bool inLinear(double vp) const;            // an op-amp's pole voltage is inside the limiter's linear part

    double h = 1.0 / kSimRate;
    std::vector<std::string> nodeNames { "0" };
    std::vector<Res> res; std::vector<Cap> cap; std::vector<Dio> dio; std::vector<Bjt> bjt;
    std::vector<Src> src; std::vector<Amp> amp; std::vector<Inv> inv; std::vector<Ind> ind;
    bool invUpdate(bool atReset);          // true if a gate flipped
    void flip(Inv& g);
    int firstCrossing(double& frac) const;
    void setH(double hh, bool backward, bool stepMode = false);   // stepMode: backward Euler for the diode capacitors only
    void buildStampBase();                     // the planned entries' constant part at the current step size
    bool be = false;                           // capacitors and inductors use backward Euler (after an edge, or a failed sample)
    void capUpdate();
    bool subStep(double hh, int depth);
    bool jump();                               // lands a regenerative flip (pseudo-transient continuation)
    double ptG = 0;                            // jump()'s pseudo-step conductance; 0 outside it
    void saveState();
    void restoreState();
    std::vector<double> xSave, jSave;
    bool predict();                            // true if it moved the starting point
    void restart();
    std::vector<double> xPrev, jStart;         // the last solution before predict(), then this sample's start
    std::vector<double> xDc, jDc, full;        // the last DC solution and its junctions; source stepping's targets
    bool haveDc = false;
    bool havePrev = false;
    int beLeft = 0;                            // samples still to solve in step mode after a breakpoint (setH)
    bool brk = false;                          // a Change::Step since the last step()
    std::vector<char> flipped;                 // gates already switched in the current edge
    double ampA0 = 1e5, ampGbw = 3e6, ampLo = 0.7, ampHi = 5.3;
    double vcritQ = 0, vcritD = 0;
    int m = 0;                                 // unknowns
    std::vector<double> g0, a, b, x, xn;       // constant matrix part, working matrix, rhs, solution, scratch
    std::vector<int> piv;
    // Sparse elimination, planned at load: pivot k is unknown col[k] of equation row rowOf[k] (each source's and
    // op-amp's equation paired with its node's, so every pivot is structurally nonzero), in a minimum-degree
    // order; the elimination then touches only the planned (filled) entries of a.
    // The planned entries live in lu (one value each, in the order of resetOff); pivOff, uOff, LEnt::off and lUpd
    // index lu. idxOfOff maps a dense offset (row * m + col) to its lu index, or -1 if not planned.
    struct LEnt { int i, off, uBegin; };       // below-pivot entry: pivot row i, its lu index, start of its update indices
    bool sparseOk = false, reference = false;
    std::vector<int> rowOf, col, pivOff, uBegin, uCol, uOff, lBegin, lUpd;
    std::vector<LEnt> lEnt;
    std::vector<int> resetOff;
    std::vector<double> resetVal, ys, pinv;   // pinv: each pivot's reciprocal
    // The planned entries' constant part for transient steps: resetVal (g0) plus every capacitor's conductance and
    // inductor's -req at the current step size and rule. Rebuilt only when those (or a resistance) change. capIdx:
    // per capacitor, the planned-entry index of (a,a), (b,b), (a,b), (b,a), or -1 where a terminal is ground;
    // indIdx: per inductor, the index of (row,row).
    const Kernel* kernel = nullptr;
    bool useKernel = true, useShortcuts = true;
    double fastITol = kStrictITol;
    void solveStep();                          // step() without the fixed-point skip
    void snapshot(std::vector<double>& s) const;
    void restore(const std::vector<double>& s);
    // 32: at rest, the output stage's last bits cycle with a period that depends on its twelve faders (sections,
    // 2026-12-09): 12 at 0 in the Machine, 30 at 0.39; a scan of 300 settings found 1-48, about 11% of them above 16
    // and 1% above 32.
    static constexpr int kMaxPeriod = 32, kRing = 2 * kMaxPeriod + 1;
    std::vector<double> ring[kRing];           // the last solved steps' states (sized at load)
    int head = 0, filled = 0;                  // ring's newest entry; how many are valid since the last change
    std::vector<double> xHist[kMaxPeriod];     // x of the last kMaxPeriod recorded steps (step()'s cheap gate)
    int xHead = 0, cool = 0;                   // cool: steps left before the gate checks again
    static constexpr int kCool = 2 * kMaxPeriod;   // x is recorded on the last kMaxPeriod of these: half
    int period = 0, cycBase = 0, phase = 0;    // 0: solving; p: skipping a cycle of p states starting at ring[cycBase]
    long long nSkip = 0;
    std::vector<double> stampBase, lu;
    std::vector<int> idxOfOff;
    // lu indices of each device's matrix entries, -1 where a terminal is ground: diodes (a,a) (k,k) (a,k) (k,a);
    // transistors [row c,b,e][column b,c,e]; op-amps (row, out) (row, pole).
    std::vector<int> dioIdx, bjtIdx, ampIdx;
    std::vector<int> capIdx, indIdx;
    double stampH = -1;
    bool stampBe = false, stampStep = false;
    bool dcOk = false;
    long long nIter = 0, nCap = 0, nFact = 0, nJump = 0;
};

} // namespace deeko
