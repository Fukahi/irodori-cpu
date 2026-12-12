"""Reads a long Japanese text aloud into one WAVE file with irodori-cpu's worker, a sentence at a time.

    python3 read-aloud.py TEXT OUT.wav [--voice VOICE.gguf|none] [--model MODEL] [--bin IRODORI] [--pause S]
                          [--paragraph-pause S] [-- WORKER OPTIONS...]

TEXT is a UTF-8 file, or - for stdin. A line break ends a paragraph; a sentence ends at 。！？!? and the closing
brackets after them. A sentence the model refuses as too long is split at its commas. The worker options after `--`
(`--threads 2 --precision int8 --seed 1 --instructions ...`) apply to every sentence.

Each sentence's speech is kept in OUT.wav.parts/ under a name made from its text and the options, so running the same
command again after an interruption speaks only what is missing. The folder is removed once OUT.wav is written.
Progress goes to stderr; one JSON line with the result goes to stdout.
"""
import argparse
import base64
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import wave

SENTENCE = re.compile(r"[^。！？!?]+(?:[。！？!?]+[」』）)\]]*|$)")


def sentences(paragraph):
    return [s.strip() for s in SENTENCE.findall(paragraph) if s.strip()]


def halves(text):
    """The text split at the comma nearest its middle, or None when it has no comma to split at."""
    commas = [i + 1 for i, c in enumerate(text[:-1]) if c in "、,，"]
    if not commas:
        return None
    cut = min(commas, key=lambda i: abs(i - len(text) / 2))
    return [text[:cut], text[cut:]]


class Worker:
    def __init__(self, command):
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8", bufsize=1)
        ready = json.loads(self.process.stdout.readline() or '{"type":"fatal","error":{"message":"the worker exited"}}')
        if ready["type"] != "ready":
            sys.exit(f"read-aloud: the worker did not start: {ready.get('error', ready)}")
        self.rate = ready["model"]["sample_rate"]
        self.count = 0

    def speak(self, text, voice):
        """The 16-bit samples of text, or the worker's error."""
        self.count += 1
        request = {"type": "synthesize", "id": str(self.count), "text": text, "voice": voice}
        self.process.stdin.write(json.dumps(request, ensure_ascii=False) + "\n")
        self.process.stdin.flush()
        pcm = bytearray()
        while True:
            line = self.process.stdout.readline()
            if not line:
                sys.exit("read-aloud: the worker exited in the middle of a sentence (out of memory?)")
            answer = json.loads(line)
            if answer.get("id") != str(self.count):
                continue
            if answer["type"] == "chunk":
                pcm += base64.b64decode(answer["pcm"])
            elif answer["type"] == "end":
                return bytes(pcm), None
            elif answer["type"] == "error":
                return None, answer["error"]

    def close(self):
        self.process.stdin.close()
        self.process.wait()


def write_wav(path, rate, pcm):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm)


def read_wav(path):
    with wave.open(path, "rb") as w:
        return w.getframerate(), w.readframes(w.getnframes())


def main():
    argv = sys.argv[1:]
    extra = argv[argv.index("--") + 1:] if "--" in argv else []
    argv = argv[:argv.index("--")] if "--" in argv else argv
    p = argparse.ArgumentParser(description="Reads a long text aloud into one WAVE file with irodori-cpu's worker.")
    p.add_argument("text")
    p.add_argument("out")
    p.add_argument("--voice", default="none", help="a voice file, or none (the default)")
    p.add_argument("--model", default="irodori-tts-v5-mf")
    p.add_argument("--bin", default=shutil.which("irodori-cpu") or os.path.expanduser("~/.local/bin/irodori-cpu"))
    p.add_argument("--pause", type=float, default=0.3, help="seconds of silence between sentences")
    p.add_argument("--paragraph-pause", type=float, default=0.7, help="seconds of silence between paragraphs")
    a = p.parse_args(argv)

    source = sys.stdin.read() if a.text == "-" else open(a.text, encoding="utf-8").read()
    paragraphs = [sentences(line) for line in source.splitlines()]
    paragraphs = [s for s in paragraphs if s]
    if not paragraphs:
        sys.exit("read-aloud: the text has nothing to read")
    if not os.access(a.bin, os.X_OK):
        sys.exit(f"read-aloud: there is no irodori-cpu at {a.bin}; install it or give --bin")
    voice = "none"
    command = [a.bin, "worker", a.model] + extra
    key = [a.model] + extra
    if a.voice != "none":
        if not os.path.isfile(a.voice):
            sys.exit(f"read-aloud: there is no voice file {a.voice}; make one with irodori-cpu voice REC.wav {a.voice}")
        voice = "v"
        command += ["--add-voice", f"v={a.voice}"]
        key.append(hashlib.sha256(open(a.voice, "rb").read()).hexdigest())
    count = sum(len(s) for s in paragraphs)
    if a.voice == "none" and count > 1 and "--seed" not in extra:
        print("read-aloud: voice none without --seed: each sentence may get another voice; make a voice file first", file=sys.stderr)

    parts = a.out + ".parts"
    os.makedirs(parts, exist_ok=True)
    worker = None
    rate = None
    made = reused = 0
    done = 0

    def piece(text):
        """The samples of text, spoken now or reused from an earlier run, split at commas when it is too long."""
        nonlocal worker, rate, made, reused
        name = hashlib.sha256(json.dumps(key + [text], ensure_ascii=False).encode()).hexdigest()[:20]
        path = os.path.join(parts, name + ".wav")
        if os.path.exists(path):
            reused += 1
            rate, pcm = read_wav(path)
            return pcm
        if worker is None:
            worker = Worker(command)
            rate = worker.rate
        pcm, error = worker.speak(text, voice)
        if error is None:
            write_wav(path + ".tmp", rate, pcm)
            os.replace(path + ".tmp", path)
            made += 1
            return pcm
        split = halves(text) if error.get("code") == "out_of_range" else None
        if split is None:
            sys.exit(f"read-aloud: cannot read 「{text}」: {error.get('message', error)}")
        return b"".join(piece(t) for t in split)

    audio = []
    for n, paragraph in enumerate(paragraphs):
        spoken = []
        for text in paragraph:
            spoken.append(piece(text))
            done += 1
            print(f"read-aloud: {done} of {count} sentences", file=sys.stderr, flush=True)
        audio.append(spoken)
    if worker is not None:
        worker.close()

    gap = b"\0\0" * int(rate * a.pause)
    paragraph_gap = b"\0\0" * int(rate * a.paragraph_pause)
    pcm = paragraph_gap.join(gap.join(spoken) for spoken in audio)
    write_wav(a.out, rate, pcm)
    shutil.rmtree(parts)
    print(json.dumps({"out": a.out, "seconds": round(len(pcm) / 2 / rate, 1), "sentences": count, "spoken": made, "reused": reused}))


main()
