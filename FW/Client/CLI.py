# AXIOM MIDI client app

import tkinter as tk
from tkinter import colorchooser, messagebox, ttk

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    raise SystemExit("pyserial is missing. Run: pip install pyserial")

SLIDERS = [("bright", "LED brightness", 0, 127), ("touch", "Touch threshold (lower = more sensitive)", 4, 64),
           ("velocity", "Note velocity", 1, 127), ("channel", "MIDI channel", 1, 16)]
CHOICES = [("effect", "LED effect", ["Solid", "Rainbow", "Only pressed keys", "Breathe"]),
           ("chord", "Chord type", ["Major", "Minor", "Sus4", "Power"])]
COLORS = [("notes", "Notes mode"), ("chords", "Chords mode"), ("drums", "Drums mode"), ("press", "Pressed key")]


class App:
    def __init__(self, root):
        self.root, self.port, self.pending = root, None, {}
        root.title("AXIOM MIDI settings")
        root.resizable(False, False)
        f = ttk.Frame(root, padding=14)
        f.grid()
        self.status = ttk.Label(f, text="Not connected")
        self.status.grid(row=0, column=0, sticky="w")
        ttk.Button(f, text="Connect", command=self.connect).grid(row=0, column=1, sticky="e")

        self.vars, self.boxes, self.swatches, row = {}, {}, {}, 1
        for key, label, lo, hi in SLIDERS:
            ttk.Label(f, text=label).grid(row=row, column=0, columnspan=2, sticky="w", pady=(8, 0))
            var = self.vars[key] = tk.IntVar(value=lo)
            tk.Scale(f, from_=lo, to=hi, orient="horizontal", length=320, variable=var,
                     command=lambda v, k=key: self.queue(k, int(float(v)))
                     ).grid(row=row + 1, column=0, columnspan=2)
            row += 2
        for key, label, names in CHOICES:
            ttk.Label(f, text=label).grid(row=row, column=0, sticky="w", pady=4)
            box = self.boxes[key] = ttk.Combobox(f, values=names, state="readonly", width=18)
            box.grid(row=row, column=1, sticky="e")
            box.bind("<<ComboboxSelected>>", lambda e, k=key: self.send(f"set {k} {self.boxes[k].current()}"))
            row += 1
        for key, label in COLORS:
            ttk.Label(f, text=label + " color").grid(row=row, column=0, sticky="w", pady=2)
            b = self.swatches[key] = tk.Button(f, width=10, command=lambda k=key: self.pick(k))
            b.grid(row=row, column=1, sticky="e")
            row += 1
        self.dim = tk.IntVar()
        ttk.Checkbutton(f, text="Dim the black keys", variable=self.dim,
                        command=lambda: self.send(f"set dim {self.dim.get()}")).grid(row=row, column=0, sticky="w")
        ttk.Button(f, text="Save to keyboard", command=self.save).grid(row=row + 1, column=0, sticky="w", pady=(12, 0))
        ttk.Button(f, text="Restore defaults", command=lambda: self.load("defaults")
                   ).grid(row=row + 1, column=1, sticky="e", pady=(12, 0))
        self.connect()

    def drop(self, message):
        if self.port:
            self.port.close()
        self.port = None
        self.status.config(text=message)

    def send(self, line):
        if not self.port:
            return False
        try:
            self.port.write((line + "\n").encode())
            return True
        except (serial.SerialException, OSError):
            self.drop("Connection lost. Press Connect.")
            return False

    def ask(self, line):
        if not self.send(line):
            return ""
        try:
            return self.port.readline().decode(errors="ignore").strip()
        except (serial.SerialException, OSError):
            self.drop("Connection lost. Press Connect.")
            return ""

    def connect(self):
        self.drop("Searching...")
        for info in list_ports.comports():
            if info.vid is None:
                continue
            try:
                self.port = serial.Serial(info.device, 115200, timeout=1, write_timeout=1)
            except (serial.SerialException, OSError):
                continue
            if self.load("get"):
                self.status.config(text=f"Connected on {info.device}")
                return
            self.drop("Searching...")
        self.drop("Keyboard not found. Plug it in, then press Connect.")

    def load(self, command):
        reply = self.ask(command).split()
        if not reply or reply[0] != "AXIOM":
            return False
        values = {k: int(v) for k, v in (item.split("=") for item in reply[1:])}
        for key, var in self.vars.items():
            var.set(values[key])
        for key, box in self.boxes.items():
            box.current(values[key])
        for key in self.swatches:
            self.paint(key, f"#{values[key]:06x}")
        self.dim.set(values["dim"])
        self.root.update_idletasks()
        self.cancel_pending()
        return True

    def queue(self, key, value):
        if key in self.pending:
            self.root.after_cancel(self.pending[key])
        self.pending[key] = self.root.after(80, lambda: (self.pending.pop(key, None), self.send(f"set {key} {value}")))

    def cancel_pending(self):
        for job in self.pending.values():
            self.root.after_cancel(job)
        self.pending.clear()

    def paint(self, key, color):
        self.swatches[key].config(bg=color, activebackground=color, text=color,
                                  fg="black" if int(color[3:5], 16) > 140 else "white")

    def pick(self, key):
        color = colorchooser.askcolor(self.swatches[key]["text"])[1]
        if color:
            self.paint(key, color)
            self.send(f"set {key} {int(color[1:], 16)}")

    def save(self):
        if self.ask("save") == "OK":
            self.status.config(text="Saved to keyboard")
        else:
            messagebox.showerror("Not saved", "The keyboard did not reply. Press Connect and try again.")


if __name__ == "__main__":
    root = tk.Tk()
    App(root)
    root.mainloop()
