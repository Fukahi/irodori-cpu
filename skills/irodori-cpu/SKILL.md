---
name: irodori-cpu
description: Speak Japanese text aloud with irodori-cpu, which runs Irodori-TTS v5 on the CPU alone, on a Linux x86-64 machine without a GPU such as Muse's VM. Covers installing or updating it, making a voice file from a recording, reading a sentence or a long text into a WAVE file, and a voice or way of speaking described in words. Use when asked to read text aloud, make speech or narration, speak in the voice of a recording, or install irodori-cpu (読み上げて、音声にして、ナレーション、この声で話して、音声合成、irodori-cpu を入れて). Not for working on irodori-cpu's own code or releases, transcription, or music.
---

# Speaking with irodori-cpu

irodori-cpu turns Japanese text into a WAVE file, in the voice of a recording or in a voice the model picks. It runs on
the CPU alone and needs about 3 GiB of memory; run one irodori-cpu process at a time.

## 1. Install it, or find it

Check every time you start, because a replaced VM loses what was installed outside the home folder:

```sh
IRODORI=$HOME/.local/bin/irodori-cpu
[ -x "$IRODORI" ] || curl -fsSL https://raw.githubusercontent.com/nyosegawa/irodori-cpu/main/install.sh | sh
"$IRODORI" --version
```

Call it by that full path: `~/.local/bin` is often not on the PATH of the shell an agent runs. `"$IRODORI" update`
installs a newer release.

On Muse, only `/home/hatch` survives a replaced VM. Keep the voice files and the speech you make under it. If `$HOME`
is not under `/home/hatch`, also run `export SPEECH_MODEL_DIR=/home/hatch/irodori-models` before each command, so that
the model (1.65 GB) is not fetched again.

## 2. Choose the model

| Model | Use it for |
|---|---|
| `irodori-tts-v5-mf` | almost everything: fast (4 steps), a recording's voice or `none`, a way of speaking (`--instructions`) |
| `irodori-tts-v5` | a voice described in words (`--voice none --voice-caption "..."`); several times slower |

The first command that names a model fetches it, which takes a few minutes; `"$IRODORI" pull irodori-tts-v5-mf` does it
ahead.

## 3. The voice

- **From a recording.** `"$IRODORI" voice REC.wav VOICE.voice.gguf`. The recording is a WAVE file of one person
  speaking clearly, without music or other voices, up to 120 s. Convert another format first if ffmpeg is there
  (`ffmpeg -i rec.m4a -ac 1 rec.wav`); otherwise ask the user for a WAVE file.
- **Consent.** Use only the user's own voice, or a voice whose speaker agreed. Irodori-TTS's license forbids imitating a
  person without their consent and making speech meant to mislead; decline such a request.
- **Without a recording.** `--voice none` lets the model pick a voice, a different one each time unless `--seed N` is
  given. For more than one sentence, settle the voice first: speak one sentence with `none` (or with `irodori-tts-v5`
  and `--voice-caption`), make a voice file from that WAVE file, and use the voice file for the rest.

## 4. A sentence or a short text

```sh
"$IRODORI" say irodori-tts-v5-mf --voice VOICE.voice.gguf --threads 2 --precision int8 \
  --text "今日はいい天気ですね。" -o out.wav
```

- On Muse's VM give `--threads 2` and `--precision int8`: it has 4 vCPUs but runs only about 1.5 of them, and more
  threads run slower. Elsewhere, leave `--threads` out and use `--precision int8` for speed.
- `--instructions "明るく元気な話し方"` sets the way of speaking, `--speed 1.2` the pace, `--seed N` the take.
  v5's tags go into the text: `[笑い]明日は晴れです。`
- One request speaks at most 60 s of speech. For more than a few sentences use step 5.
- `say` prints the seconds of speech it made; tell the user where the file is and how long it is.

## 5. A long text

Run `scripts/read-aloud.py` (beside this file); it reads the text a sentence at a time with one worker and writes one
WAVE file with pauses between sentences and paragraphs:

```sh
python3 <this skill>/scripts/read-aloud.py text.txt out.wav --voice VOICE.voice.gguf \
  -- --threads 2 --precision int8
```

Options after `--` apply to every sentence (`--instructions`, `--speed`, `--seed`). It splits a sentence that is too
long at its commas. Run it in the foreground and wait: on Muse a process left in the background may stop when you end
your turn. If it stops, run the same command again; it keeps each sentence's speech in `out.wav.parts/` and speaks only
what is missing.

## 6. When the reading is wrong

- A word read wrongly: write it in hiragana or katakana in the text and speak it again.
- `unsupported` naming `voice_caption`: `irodori-tts-v5-mf` does not take it; use `irodori-tts-v5`.
- `out_of_range` naming the length: the text is too long for one request; split it, or use step 5.
- An error that the CPU lacks AVX512_BF16 or AVX512_VNNI: leave `--precision` out.
- The process is killed: another process took the memory; run one at a time, and `--precision int8` uses less.
