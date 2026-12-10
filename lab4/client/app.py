#!/usr/bin/env python3
"""Tkinter client for the SDK-1.1M code lock lab."""

from __future__ import annotations

import argparse
import json
import queue
import threading
import time
from datetime import datetime
from pathlib import Path
import tkinter as tk
from tkinter import messagebox, ttk
from tkinter.scrolledtext import ScrolledText

try:
    import serial
except ImportError as exc:  # pragma: no cover - startup dependency check
    raise SystemExit(
        "Missing pyserial. Install it with: "
        "python3 -m pip install -r requirements.txt"
    ) from exc


BAUD_RATE = 9600
MAX_PASSWORD_LENGTH = 8
LOG_DIRECTORY = Path(__file__).resolve().parent / "logs"


def timestamp() -> str:
    return datetime.now().astimezone().isoformat(timespec="milliseconds")


class SerialWorker(threading.Thread):
    """Owns serial reads/writes and records every protocol line as JSONL."""

    def __init__(self, port: str, events: queue.Queue[tuple]) -> None:
        super().__init__(name="serial-worker", daemon=True)
        self.port = port
        self.events = events
        self.commands: queue.Queue[str] = queue.Queue()
        self.stop_requested = threading.Event()
        self.ser = serial.Serial(
            port=port,
            baudrate=BAUD_RATE,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            timeout=0.1,
            write_timeout=1.0,
        )
        LOG_DIRECTORY.mkdir(parents=True, exist_ok=True)
        log_name = datetime.now().strftime("lab3_uart_%Y%m%d_%H%M%S.jsonl")
        self.log_path = LOG_DIRECTORY / log_name
        self.log_file = self.log_path.open("a", encoding="utf-8")
        self.first_pong_seen = False
        self.next_ping_at = 0.0

    def send(self, line: str) -> None:
        self.commands.put(line)

    def _record(self, direction: str, line: str) -> None:
        at = timestamp()
        json.dump(
            {"timestamp": at, "direction": direction, "data": line},
            self.log_file,
            ensure_ascii=False,
        )
        self.log_file.write("\n")
        self.log_file.flush()
        self.events.put((direction.lower(), at, line))

    def _write_line(self, line: str) -> None:
        payload = (line + "\n").encode("ascii")
        self.ser.write(payload)
        self.ser.flush()
        self._record("TX", line)

    def run(self) -> None:
        try:
            # The first command is sent as soon as the serial port is open.
            self._write_line("PING")
            self.next_ping_at = time.monotonic() + 1.0

            while not self.stop_requested.is_set():
                try:
                    line = self.commands.get_nowait()
                except queue.Empty:
                    line = None

                if line is not None:
                    self._write_line(line)

                received = self.ser.readline()
                if received:
                    text = received.decode("ascii", errors="replace").strip()
                    if text:
                        self._record("RX", text)
                        if text.startswith("PONG|"):
                            self.first_pong_seen = True

                if not self.first_pong_seen and time.monotonic() >= self.next_ping_at:
                    self._write_line("PING")
                    self.next_ping_at = time.monotonic() + 1.0
        except (serial.SerialException, OSError, UnicodeEncodeError) as exc:
            self.events.put(("error", timestamp(), str(exc)))
        finally:
            try:
                self.ser.close()
            finally:
                self.log_file.close()
                self.events.put(("closed", timestamp(), "Serial port closed"))

    def close(self) -> None:
        self.stop_requested.set()


class CodeLockClient:
    def __init__(self, root: tk.Tk, worker: SerialWorker) -> None:
        self.root = root
        self.worker = worker
        self.events = worker.events
        self.suppress_entry_events = False
        self.status = tk.StringVar(value="Открываю соединение…")
        self.connection = tk.StringVar(value=f"Порт: {worker.port} · 9600 8N1")
        self.auth_code = tk.StringVar()
        self.new_code = tk.StringVar()

        root.title("Кодовый замок · лабораторная 3")
        root.geometry("800x620")
        root.minsize(680, 520)

        outer = ttk.Frame(root, padding=16)
        outer.pack(fill="both", expand=True)

        ttk.Label(outer, text="Кодовый замок", font=("TkDefaultFont", 18, "bold")).pack(
            anchor="w"
        )
        ttk.Label(outer, textvariable=self.connection).pack(anchor="w", pady=(2, 12))

        auth_frame = ttk.LabelFrame(outer, text="Получить доступ", padding=12)
        auth_frame.pack(fill="x", pady=(0, 10))
        ttk.Label(
            auth_frame,
            text="Введите до 8 латинских букв или цифр. Ввод сразу отображается на OLED.",
        ).pack(anchor="w")

        row = ttk.Frame(auth_frame)
        row.pack(fill="x", pady=(8, 0))
        self.auth_entry = ttk.Entry(
            row,
            textvariable=self.auth_code,
            show="•",
            validate="key",
            validatecommand=(root.register(self._valid_password), "%P"),
            width=24,
        )
        self.auth_entry.pack(side="left", fill="x", expand=True)
        self.auth_button = ttk.Button(row, text="Проверить пароль", command=self._check)
        self.auth_button.pack(side="left", padx=(8, 0))

        change_frame = ttk.LabelFrame(outer, text="Изменить пароль", padding=12)
        change_frame.pack(fill="x", pady=(0, 10))
        ttk.Label(
            change_frame,
            text="Новый пароль будет сохранён в EEPROM MCP79411 и останется после перезапуска.",
        ).pack(anchor="w")
        new_row = ttk.Frame(change_frame)
        new_row.pack(fill="x", pady=(8, 0))
        self.new_entry = ttk.Entry(
            new_row,
            textvariable=self.new_code,
            show="•",
            validate="key",
            validatecommand=(root.register(self._valid_password), "%P"),
            width=24,
        )
        self.new_entry.pack(side="left", fill="x", expand=True)
        self.save_button = ttk.Button(
            new_row, text="Сохранить новый пароль", command=self._save_new
        )
        self.save_button.pack(side="left", padx=(8, 0))
        self.save_button.state(["disabled"])

        ttk.Label(outer, textvariable=self.status, font=("TkDefaultFont", 12, "bold")).pack(
            anchor="w", pady=(2, 10)
        )

        log_frame = ttk.LabelFrame(outer, text="Обмен по UART · журналируется в файл", padding=8)
        log_frame.pack(fill="both", expand=True)
        self.log_view = ScrolledText(log_frame, height=12, state="disabled", wrap="word")
        self.log_view.pack(fill="both", expand=True)
        ttk.Label(outer, text=f"Файл журнала: {worker.log_path}").pack(
            anchor="w", pady=(7, 0)
        )

        self.auth_code.trace_add("write", self._auth_changed)
        self.new_code.trace_add("write", self._new_code_changed)
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.root.after(50, self._drain_events)

    @staticmethod
    def _valid_password(value: str) -> bool:
        if len(value) > MAX_PASSWORD_LENGTH:
            return False
        return all(char.isascii() and char.isalnum() for char in value)

    def _auth_changed(self, *_args: str) -> None:
        if not self.suppress_entry_events:
            self.worker.send(f"EDIT|AUTH|{self.auth_code.get()}")

    def _new_code_changed(self, *_args: str) -> None:
        if not self.suppress_entry_events:
            value = self.new_code.get()
            self.worker.send(f"EDIT|NEW|{value}")
            self.save_button.state(["!disabled"] if value else ["disabled"])

    def _check(self) -> None:
        self.worker.send("AUTH")

    def _save_new(self) -> None:
        value = self.new_code.get()
        if not value:
            return
        if not messagebox.askyesno(
            "Подтверждение",
            f"Сохранить новый пароль длиной {len(value)} в EEPROM и сделать активным?",
            parent=self.root,
        ):
            return
        self.worker.send(f"SET|{value}")

    def _append_log(self, direction: str, at: str, data: str) -> None:
        short_time = at.split("T")[-1]
        self.log_view.configure(state="normal")
        self.log_view.insert("end", f"{short_time}  {direction.upper():>3}  {data}\n")
        self.log_view.see("end")
        self.log_view.configure(state="disabled")

    def _set_entry_silently(self, variable: tk.StringVar, value: str) -> None:
        self.suppress_entry_events = True
        variable.set(value)
        self.suppress_entry_events = False
        if variable is self.new_code:
            self.save_button.state(["!disabled"] if value else ["disabled"])

    def _handle_received(self, line: str) -> None:
        parts = line.split("|")
        if parts[0] in ("PONG", "READY"):
            eeprom = "EEPROM_OK" in parts
            oled = "OLED_OK" in parts
            if eeprom and oled:
                self.connection.set(f"Стенд подключён: {self.worker.port} · OLED и EEPROM готовы")
            elif eeprom:
                self.connection.set(f"Стенд подключён: {self.worker.port} · OLED недоступен")
            else:
                self.connection.set(f"Стенд подключён: {self.worker.port} · ошибка EEPROM")
            if parts[0] == "READY":
                self.status.set("Стенд готов. Введите пароль.")
            return

        if parts[0] == "EVENT" and len(parts) >= 3 and parts[1] == "RESET":
            if parts[2] == "AUTH":
                self._set_entry_silently(self.auth_code, "")
            elif parts[2] == "NEW":
                self._set_entry_silently(self.new_code, "")
            return

        if parts[0] == "STATUS" and len(parts) >= 2:
            messages = {
                "READY": "Готово. Введите пароль.",
                "AUTH_INPUT": "Пароль вводится…",
                "READY_TO_CHECK": "Пароль введён. Нажмите «Проверить пароль».",
                "NEW_INPUT": "Редактируется новый пароль.",
                "ACCESS": "Пароль верный: доступ открыт на 3 секунды.",
                "SYMBOL_ERROR": "Неверный символ, ввод сброшен.",
                "LOCKED": "Три ошибки: замок заблокирован на 5 секунд.",
                "TIMEOUT": "Ввод сброшен по тайм-ауту.",
                "INCOMPLETE": "Введите пароль полностью перед проверкой.",
                "SAVED": "Новый пароль записан в EEPROM.",
                "EEPROM_ERROR": "EEPROM недоступна: пароль не сохранён.",
                "BAD_FORMAT": "Допустимы только 1–8 латинских букв и цифр.",
                "UART_INTERRUPT": "UART работает в режиме прерываний.",
                "UART_POLLING": "UART работает в режиме опроса.",
            }
            self.status.set(messages.get(parts[1], line))
            if parts[1] == "READY":
                self._set_entry_silently(self.auth_code, "")
            return

        self.status.set(line)

    def _drain_events(self) -> None:
        while True:
            try:
                event, at, data = self.events.get_nowait()
            except queue.Empty:
                break

            if event in ("tx", "rx"):
                self._append_log(event, at, data)
                if event == "rx":
                    self._handle_received(data)
            elif event == "error":
                self.connection.set(f"Ошибка соединения: {data}")
                self.status.set("Проверьте порт и подключение USB-UART.")
            elif event == "closed":
                self.connection.set(f"Порт закрыт: {self.worker.port}")

        if self.root.winfo_exists():
            self.root.after(50, self._drain_events)

    def close(self) -> None:
        self.worker.close()
        self.root.destroy()


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="GUI client for the SDK-1.1M Lab 3 code lock"
    )
    parser.add_argument(
        "port",
        help="serial port passed at startup, for example COM3 or /dev/cu.usbmodem1101",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    events: queue.Queue[tuple] = queue.Queue()
    try:
        worker = SerialWorker(args.port, events)
    except (serial.SerialException, OSError) as exc:
        raise SystemExit(f"Cannot open serial port {args.port}: {exc}") from exc

    root = tk.Tk()
    CodeLockClient(root, worker)
    worker.start()
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
