"""Nachbau der Ausgleichsrechnung aus coordinator_cycle_() zum Durchspielen von Fällen.

Starten: python3 test/bilanz.py
"""
AUTO, MANUAL, OFF = 0, 1, 2
ALT, IN, OUT = 0, 1, 2

def zyklus(knoten, s=40.0, phase=0, comp_max=80.0):
    fixed_grp = [0.0, 0.0]; auto_w = [0.0, 0.0]; fin = fout = 0.0; singles = 0; entries = []
    for k in sorted(knoten, key=lambda k: k["adr"]):
        own = 0.0 if k["mode"] == OFF else (k["manual"] if k["mode"] == MANUAL else s)
        w = k["flow"] / 100.0
        fixed = k["mode"] == MANUAL and k["dir"] != ALT
        e = dict(adr=k["adr"], speed=own, auto=False, group=None, fans=k["fans"])
        if k["fans"] >= 2:
            if fixed:
                if k["dir"] == IN: fin += 2 * own * w
                else: fout += 2 * own * w
            else:
                fixed_grp[0] += own * w; fixed_grp[1] += own * w
        else:
            e["group"] = singles % 2; singles += 1
            if fixed:
                if k["dir"] == IN: fin += own * w
                else: fout += own * w
            elif k["mode"] == AUTO:
                e["auto"] = True; auto_w[e["group"]] += w
            else:
                fixed_grp[e["group"]] += own * w
        entries.append(e)
    gi = 0 if phase == 0 else 1; go = 1 - gi
    sp = [s, s]
    fi = lambda: fixed_grp[gi] + auto_w[gi] * sp[gi] + fin
    fo = lambda: fixed_grp[go] + auto_w[go] * sp[go] + fout
    diff = fi() - fo(); head = max(0.0, comp_max - s)
    if diff > 0.5:
        if auto_w[go] > 0:
            add = min(diff / auto_w[go], head); sp[go] += add; diff -= add * auto_w[go]
        if diff > 0.5 and auto_w[gi] > 0:
            sp[gi] -= min(diff / auto_w[gi], sp[gi])
    elif diff < -0.5:
        diff = -diff
        if auto_w[gi] > 0:
            add = min(diff / auto_w[gi], head); sp[gi] += add; diff -= add * auto_w[gi]
        if diff > 0.5 and auto_w[go] > 0:
            sp[go] -= min(diff / auto_w[go], sp[go])
    for e in entries:
        if e["auto"]: e["speed"] = sp[e["group"]]
    return fi(), fo(), fi() - fo(), sp, gi

def einzel(adr, mode=AUTO, manual=40, d=ALT): return dict(adr=adr, fans=1, flow=100, mode=mode, manual=manual, dir=d)
def twin(adr, mode=AUTO, manual=40, d=ALT): return dict(adr=adr, fans=2, flow=50, mode=mode, manual=manual, dir=d)

def zeige(titel, knoten, s=40):
    print(f"\n{titel}")
    for phase in (0, 1):
        fi, fo, bal, sp, gi = zyklus(knoten, s=s, phase=phase)
        print(f"  Phase {phase}: Zuluft {fi:6.1f}  Abluft {fo:6.1f}  Bilanz {bal:+6.1f}   "
              f"Gruppe A {sp[0]:5.1f} %  Gruppe B {sp[1]:5.1f} %  (Zuluft-Gruppe {'AB'[gi]})")

og = [einzel(a) for a in range(7, 13)] + [twin(13), twin(14)]
zeige("OG normal (6 Einzel + 2 Twin, Automatik 40 %)", og)
og2 = [einzel(a) for a in range(7, 13)] + [twin(13, MANUAL, 40, IN), twin(14)]
zeige("OG: Twin 13 manuell beide Lüfter Zuluft 40 % (= 40 % eines Einzelgeräts)", og2)
og3 = [einzel(a) for a in range(7, 13)] + [twin(13, MANUAL, 100, OUT), twin(14)]
zeige("OG: Twin 13 manuell beide Lüfter Abluft 100 %", og3)
og4 = [einzel(a) for a in range(7, 13)] + [twin(13, MANUAL, 80, ALT), twin(14)]
zeige("OG: Twin 13 manuell Wechselbetrieb 80 % (in sich ausgeglichen)", og4)
eg = [einzel(a) for a in range(1, 7)]
zeige("EG normal (6 Einzel, Automatik 40 %)", eg)
eg2 = [einzel(1, MANUAL, 100, IN)] + [einzel(a) for a in range(2, 7)]
zeige("EG: Knoten 1 manuell Zuluft 100 %", eg2)
eg3 = [einzel(1, MANUAL, 100, IN), einzel(2, MANUAL, 100, IN), einzel(3, MANUAL, 100, IN)] + [einzel(a) for a in range(4, 7)]
zeige("EG: drei Knoten manuell Zuluft 100 % (Ausgleich reicht nicht)", eg3)
eg4 = [einzel(1, OFF), einzel(3, OFF)] + [einzel(a) for a in (2, 4, 5, 6)]
zeige("EG: Knoten 1 und 3 aus (beide Gruppe A)", eg4)
eg5 = [einzel(1, MANUAL, 60, IN)] + [einzel(a) for a in range(2, 7)]
zeige("EG: Stockwerk aus (0 %), Knoten 1 manuell Zuluft 60 %", eg5, s=0)
