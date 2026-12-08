#!/usr/bin/env python3
"""Fixtures da v1.9 (radio e TV pela Internet), codificadas pelo ffmpeg:
  v19/radio.mp3   MPEG-1 Layer III 128 kbit/s CBR 44,1 kHz estereo, sem ID3/Xing (como um fluxo Icecast)
  v19/tv.ts       MPEG-TS com H.264 (Main, 160x96, 25 q/s, 2 s) + AAC-LC 44,1 kHz (ADTS)
  v19/tv_mp3.ts   MPEG-TS com H.264 + MP3 (stream_type 0x03/0x04)
  v19/hls/        HLS VOD: index.m3u8 + seg0.ts.. (segmentos de 1 s)
  v19/tv.info     numero de quadros de video (ffprobe) para conferir o demux+decoder
  v1.10:
  v19/hls_aes/    os mesmos segmentos cifrados pelo OpenSSL (AES-128-CBC, PKCS#7): seg0 com IV
                  explicito na tag, seg1 com IV implicito (= numero de sequencia), chave.key de 16 bytes
  v19/hls_v/      HLS so de video (-an) e v19/hls_a/ so de audio (-vn), para #EXT-X-MEDIA TYPE=AUDIO
  v2.0:
  v19/fmp4/       HLS fMP4/CMAF (init.mp4 + seg0.m4s); v19/tv_vidonly.ts (video sem audio);
                  v19/radio.ogg (Ogg Vorbis, para o radio)
"""
import os, subprocess, sys

def ff(args):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"] + args, check=True)

def main(out):
    d = os.path.join(out, "v19")
    os.makedirs(os.path.join(d, "hls"), exist_ok=True)
    ff(["-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=8", "-f", "lavfi", "-i", "sine=frequency=660:sample_rate=44100:duration=8",
        "-filter_complex", "[0][1]amerge=inputs=2", "-ac", "2", "-c:a", "libmp3lame", "-b:a", "128k", "-write_xing", "0", "-id3v2_version", "0",
        os.path.join(d, "radio.mp3")])
    ff(["-f", "lavfi", "-i", "sine=frequency=330:sample_rate=44100:duration=8", "-f", "lavfi", "-i", "sine=frequency=550:sample_rate=44100:duration=8",
        "-filter_complex", "[0][1]amerge=inputs=2", "-ac", "2", "-c:a", "aac", "-b:a", "128k", "-f", "adts", os.path.join(d, "radio.aac")])
    vid = ["-f", "lavfi", "-i", "testsrc=size=160x96:rate=25:duration=2", "-f", "lavfi", "-i", "sine=frequency=500:sample_rate=44100:duration=2",
           "-c:v", "libx264", "-profile:v", "main", "-pix_fmt", "yuv420p", "-g", "25", "-bf", "0", "-x264-params", "keyint=25:min-keyint=25:scenecut=0"]
    ff(vid + ["-c:a", "aac", "-b:a", "96k", "-f", "mpegts", os.path.join(d, "tv.ts")])
    vb = [x if x != "0" or i != vid.index("-bf") + 1 else "2" for i, x in enumerate(vid)]
    ff(vb + ["-x264-params", "keyint=25:min-keyint=25:scenecut=0:b-pyramid=normal:bframes=2", "-c:a", "aac", "-b:a", "96k", "-f", "mpegts", os.path.join(d, "tv_b.ts")])
    ff(vid + ["-c:a", "libmp3lame", "-b:a", "96k", "-f", "mpegts", os.path.join(d, "tv_mp3.ts")])
    ff(vid + ["-c:a", "aac", "-b:a", "96k", "-f", "hls", "-hls_time", "1", "-hls_playlist_type", "vod",
              "-hls_segment_filename", os.path.join(d, "hls", "seg%d.ts"), os.path.join(d, "hls", "index.m3u8")])
    # v1.10: HLS AES-128 cifrado por uma implementacao independente (OpenSSL)
    ka = os.path.join(d, "hls_aes"); os.makedirs(ka, exist_ok=True)
    key = bytes(range(0xA0, 0xB0)); open(os.path.join(ka, "chave.key"), "wb").write(key)
    iv0 = "000102030405060708090a0b0c0d0e0f"
    lines = open(os.path.join(d, "hls", "index.m3u8")).read().splitlines()
    seq = next((int(l.split(":")[1]) for l in lines if l.startswith("#EXT-X-MEDIA-SEQUENCE:")), 0)
    out, k = [], 0
    for l in lines:
        if l and not l.startswith("#"):
            iv = iv0 if k == 0 else "%032x" % (seq + k)
            subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", iv, "-in", os.path.join(d, "hls", l),
                            "-out", os.path.join(ka, l + ".enc")], check=True)
            out.insert(len(out) - 1, '#EXT-X-KEY:METHOD=AES-128,URI="chave.key"' + (",IV=0x" + iv0 if k == 0 else ""))
            out.append(l + ".enc"); k += 1
        else:
            out.append(l)
    open(os.path.join(ka, "index.m3u8"), "w").write("\n".join(out) + "\n")
    # v1.10: faixas separadas (video sem audio + audio sem video)
    for sub, extra, pat in (("hls_v", ["-an"], "seg%d.ts"), ("hls_a", ["-vn"], "aseg%d.ts")):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
        ff(vid + ["-c:a", "aac", "-b:a", "96k"] + extra + ["-f", "hls", "-hls_time", "1", "-hls_playlist_type", "vod",
                  "-hls_segment_filename", os.path.join(d, sub, pat), os.path.join(d, sub, "index.m3u8")])
    n = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames", "-show_entries", "stream=nb_read_frames",
                        "-of", "csv=p=0", os.path.join(d, "tv.ts")], capture_output=True, text=True, check=True).stdout.strip()
    nb = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames", "-show_entries", "stream=nb_read_frames",
                         "-of", "csv=p=0", os.path.join(d, "tv_b.ts")], capture_output=True, text=True, check=True).stdout.strip()
    open(os.path.join(d, "tv_b.info"), "w").write(nb.split()[0] + "\n")
    open(os.path.join(d, "tv.info"), "w").write(n.split()[0] + "\n")
    # v2.0: fMP4/CMAF HLS (init.mp4 + seg0.m4s) e video-only TS (para teste de #EXT-X-MEDIA audio separado)
    fdir = os.path.join(d, "fmp4")
    os.makedirs(fdir, exist_ok=True)
    ff(vid + ["-c:a", "aac", "-b:a", "96k", "-f", "hls", "-hls_time", "1", "-hls_playlist_type", "vod",
              "-hls_segment_type", "fmp4", "-hls_fmp4_init_filename", "init.mp4",
              "-hls_segment_filename", os.path.join(fdir, "seg%d.m4s"), os.path.join(fdir, "index.m3u8")])
    ff(["-f", "lavfi", "-i", "testsrc=size=160x96:rate=25:duration=1",
        "-c:v", "libx264", "-profile:v", "main", "-pix_fmt", "yuv420p", "-g", "25", "-bf", "0",
        "-an", "-f", "mpegts", os.path.join(d, "tv_vidonly.ts")])
    ff(["-f", "lavfi", "-i", "sine=frequency=440:sample_rate=44100:duration=3", "-ac", "2", "-c:a", "libvorbis", "-q:a", "3", os.path.join(d, "radio.ogg")])

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "build/fixtures")

