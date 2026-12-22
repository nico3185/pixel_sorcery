#!/usr/bin/env python3
"""play_levels_app.py [GAME...]: play coverage in a window (Tk) - a tab per game, each level a button in the game's
play order, coloured by coverage (green played to the end, orange partly, red never). A click plays the level on the
cartridge (play_levels.py play); when the game closes, that game's colours update in place. Needs a Python with Tk
(play_levels.sh finds one: Homebrew's python3.13); the work is play_levels.py's, standard library only."""
import os, queue, sys, threading
import tkinter as tk
from tkinter import ttk
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import play_levels as pl

COLOR = {'done': '#1d7a44', 'part': '#a85400', 'never': '#b3302a'}   # dark enough for white text (4.5:1 and over)
HOVER = {'done': '#155c33', 'part': '#884400', 'never': '#922520'}     # hover: darker still
WAIT = '#5b6170'


class App:
    def __init__(self, root, games):
        self.root, self.games, self.busy = root, games, None
        root.title('Play Coverage')
        root.geometry('980x640')
        top = ttk.Frame(root, padding=(12, 10, 12, 0)); top.pack(fill='x')
        ttk.Label(top, text='Play Coverage', font=('Helvetica', 18, 'bold')).pack(side='left')
        for k, t in (('done', 'played to the end'), ('part', 'partly'), ('never', 'never')):
            tk.Label(top, text=f'  {t}  ', bg=COLOR[k], fg='white', font=('Helvetica', 11, 'bold')).pack(side='right', padx=3)
        self.status = tk.StringVar(value='working out which levels your plays reach...')
        ttk.Label(root, textvariable=self.status, padding=(12, 4)).pack(fill='x')
        self.nb = ttk.Notebook(root); self.nb.pack(fill='both', expand=True, padx=10, pady=(0, 10))
        self.tabs, self.buttons, self.counts = {}, {}, {}
        for g in games:
            f = ttk.Frame(self.nb, padding=8); self.nb.add(f, text=pl.NAMES.get(g, g)); self.tabs[g] = f
            self.counts[g] = tk.StringVar(value='working out...')
            ttk.Label(f, textvariable=self.counts[g]).grid(row=0, column=0, columnspan=4, sticky='w', pady=(0, 6))
            for i, name in enumerate(pl.starts(g)):
                # a Label, not a Button: macOS draws its own buttons and ignores their colour (white on light grey)
                b = tk.Label(f, text=f'{pl.nice(g, name)}\n{name}', width=28, height=3, bg=WAIT, fg='white',
                             font=('Helvetica', 12, 'bold'), cursor='hand2', justify='center')
                b.st = None
                b.bind('<Button-1>', lambda e, g=g, n=name: self.play(g, n))
                b.bind('<Enter>', lambda e, b=b: b.st and b.config(bg=HOVER[b.st]))
                b.bind('<Leave>', lambda e, b=b: b.st and b.config(bg=COLOR[b.st]))
                b.grid(row=1 + i // 4, column=i % 4, padx=4, pady=4, sticky='nsew')
                self.buttons[(g, name)] = b
        self.q = queue.Queue(); self.pump()
        threading.Thread(target=self.work, args=(games,), daemon=True).start()

    def ui(self, fn, *a): self.q.put((fn, a))           # Tk only from its own thread: queued, run by pump()

    def pump(self):
        while not self.q.empty():
            fn, a = self.q.get()
            try: fn(*a)
            except Exception as e: self.status.set(f'display: {e}')
        self.root.after(200, self.pump)

    def show(self, g, rows):
        n = {k: 0 for k in COLOR}; cnt = pl.counts(g)          # plays per level (plays.sqlite)
        for name, lv, st, plays in rows:
            n[st] += 1; b = self.buttons.get((g, name))
            p, c = cnt.get(name, (0, 0))
            tally = f'{p} play{"s" if p != 1 else ""}, {c or 0} to the end' if p else 'never played'
            if b: b.st = st; b.config(bg=COLOR[st], text=f'{pl.nice(g, name)}\n{name} - {tally}')
        self.counts[g].set(f'{n["done"]} played to the end, {n["part"]} partly, {n["never"]} never')

    def work(self, gs):
        for g in gs:
            try:
                rows = pl.coverage(g, lambda d, t, g=g: self.ui(self.status.set, f'{pl.NAMES.get(g, g)}: {d} of {t} recordings...'))
                self.ui(self.show, g, rows)
            except BaseException as e: self.ui(self.status.set, f'{pl.NAMES.get(g, g)}: {e}')
        if not self.busy: self.ui(self.status.set, 'click a level to play it')

    def play(self, g, name):
        if self.busy: return
        self.busy = f'{pl.NAMES.get(g, g)}, {pl.nice(g, name)}'
        self.status.set(f'playing {self.busy} - finish the act (it closes by itself) or close the game window')
        def run():
            try: pl.cmd_play(g, name)
            except BaseException as e: self.ui(self.status.set, f'{self.busy}: {e}')
            self.busy = None
            self.ui(self.status.set, f'counting your new play ({pl.NAMES.get(g, g)})...')
            self.work([g])
        threading.Thread(target=run, daemon=True).start()


if __name__ == '__main__':
    games = [g for g in (sys.argv[1:] or pl.GAMES) if os.path.isdir(os.path.join(pl.ROOT, 'games', g)) and pl.starts(g)]
    root = tk.Tk(); App(root, games); root.mainloop()
