// 以 P4 引擎離線渲染 5.1 / 7.1 / 7.1.4 音檔 (與韌體相同的程式碼)。stdin：48 kHz 6、8 或 12 聲道 s32le (順序 FL FR FC LFE BL BR SL SR TFL TFR TBL TBR)；stdout：立體聲 f32le
//   ffmpeg -i in.mp4 -ac 6 -ar 48000 -f s32le - | render_wav main/brir_data.bin <profile> <room> <bypass> [channels=6] | ffmpeg -f f32le -ar 48000 -ac 2 -i - out.wav
#include <stdio.h>
#include <stdlib.h>
#include "hrtf_engine.h"

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END); long len = ftell(f); rewind(f);
    uint8_t *blob = malloc((size_t)len);
    if (fread(blob, 1, (size_t)len, f) != (size_t)len) return 2;
    fclose(f);
    hrtf_params_t p; hrtf_params_default(&p);
    p.profile = (uint8_t)atoi(argv[2]); p.room = (uint8_t)atoi(argv[3]); p.bypass = atoi(argv[4]) != 0;
    const int ch = argc > 5 ? atoi(argv[5]) : 6;
    static const int map[HRTF_LAYOUT_USB_COUNT][12] = { { 0, 1, 2, 3, 4, 5 }, { 0, 1, 2, 3, 6, 7, 4, 5 }, { 0, 1, 2, 3, 6, 7, 4, 5, 8, 9, 10, 11 } };
    p.layout = (ch == 12) ? HRTF_LAYOUT_714 : (ch == 8) ? HRTF_LAYOUT_71 : HRTF_LAYOUT_51;
    hrtf_engine_set_params(&p);
    if (!hrtf_engine_init(blob, (size_t)len, 48000)) return 1;
    static int32_t raw[DSP_BLOCK_FRAMES * 12], in[DSP_BLOCK_FRAMES][AUDIO_IN_CHANNELS]; static float l[DSP_BLOCK_FRAMES], r[DSP_BLOCK_FRAMES], o[DSP_BLOCK_FRAMES * 2];
    size_t n; int tail = 48000 / DSP_BLOCK_FRAMES;
    while ((n = fread(raw, (size_t)ch * 4, DSP_BLOCK_FRAMES, stdin)) > 0 || tail-- > 0) {
        for (size_t i = 0; i < DSP_BLOCK_FRAMES; i++) for (int c = 0; c < ch; c++) in[i][map[p.layout][c]] = i < n ? raw[i * (size_t)ch + (size_t)c] : 0;
        hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in, l, r);
        for (size_t i = 0; i < DSP_BLOCK_FRAMES; i++) { o[2 * i] = l[i]; o[2 * i + 1] = r[i]; }
        fwrite(o, 4, DSP_BLOCK_FRAMES * 2, stdout);
    }
    return 0;
}
