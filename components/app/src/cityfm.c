// City Radio exclusive mode. This is intentionally a small, synchronous
// receive -> decode -> I2S path like leo-radio's player, separate from the
// XiaoZhi cloud/voice/radio worker. No TLS or compressed jitter FIFO is used
// for these plain-HTTP public MP3 streams.
#include "app/cityfm.h"
#include "presentation/ui_theme.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/hal_audio.h"
#include "decoder/impl/esp_mp3_dec.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "cityfm";
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
typedef struct { const char *name, *band, *scope, *url; } station_t;
// One verified on-air Shaoguan local stream. The rest are public provincial
// streams, explicitly labelled, so choosing Shaoguan gives several choices.
static const station_t STATIONS[] = {
    {"韶关综合广播", "FM105.7", "本地电台", "http://lhttp-hw.qtfm.cn/live/5022074/64k.mp3"},
    {"广东城市之声", "广东", "省内电台", "http://lhttp.qingting.fm/live/469/64k.mp3"},
    {"广东文体广播", "广东", "省内电台", "http://lhttp.qingting.fm/live/471/64k.mp3"},
    {"广东珠江经济台", "广东", "省内电台", "http://lhttp.qingting.fm/live/1259/64k.mp3"},
};
typedef enum { ST_STOPPED, ST_CONNECT, ST_BUFFER, ST_PLAY, ST_PAUSE, ST_RETRY, ST_ERROR } city_state_t;
static struct {
    app_plays_config_t c;
    TaskHandle_t task;
    atomic_bool active, wanted;
    atomic_uint station, generation;
    atomic_int state;
    const char *status;
    bool owned;
} P;

static unsigned s_volume(void) { return P.c.get_volume ? P.c.get_volume(P.c.user) : 60; }
static void set_status(city_state_t st, const char *msg) {
    P.status = msg;
    atomic_store(&P.state, st);
}

// ---- LEO-style stream attempt: bounded input and PCM output, no FIFO. ----
typedef struct {
    void *decoder;
    uint8_t input[1536];
    int16_t pcm[2304];
    unsigned used, bad, channels, rate;
    bool format_ready, played, failed;
    unsigned received, pcm_bytes, writes;
    int64_t started;
    unsigned station, generation;
} city_dec_t;
static size_t mp3_frame_bytes(const uint8_t *p) {
    static const uint16_t v1[] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
    static const uint16_t v2[] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
    static const unsigned rates[] = {44100, 48000, 32000};
    unsigned ver=(p[1]>>3)&3, sr=(p[2]>>2)&3;
    if(p[0]!=0xff||(p[1]&0xe0)!=0xe0||ver==1||(p[1]&6)!=2||sr==3)return 0;
    unsigned bitrate=(ver==3?v1:v2)[p[2]>>4]; if(!bitrate)return 0;
    unsigned rate=rates[sr]>>(ver==3?0:ver==2?1:2);
    return (ver==3?144000u:72000u)*bitrate/rate+((p[2]>>1)&1);
}
static bool still_current(unsigned generation) {
    return atomic_load(&P.active) && atomic_load(&P.wanted) && atomic_load(&P.generation)==generation;
}
static bool city_decode_frame(city_dec_t *d) {
    if(!d->decoder && esp_mp3_dec_open(NULL,0,&d->decoder)!=ESP_AUDIO_ERR_OK){ESP_LOGE(TAG,"MP3 decoder open failed");return false;}
    esp_audio_dec_in_raw_t in={.buffer=d->input,.len=d->used};
    esp_audio_dec_out_frame_t out={.buffer=(uint8_t*)d->pcm,.len=sizeof d->pcm};
    esp_audio_dec_info_t info={0};
    esp_audio_err_t rc=esp_mp3_dec_decode(d->decoder,&in,&out,&info);
    if(rc==ESP_AUDIO_ERR_MEM_LACK){ESP_LOGE(TAG,"decoder memory lack");return false;}
    if(rc!=ESP_AUDIO_ERR_OK||!out.decoded_size)return ++d->bad<=16;
    if(out.decoded_size>sizeof d->pcm||info.bits_per_sample!=16||(info.channel!=1&&info.channel!=2)||
       out.decoded_size%(2*info.channel)||info.sample_rate<8000||info.sample_rate>48000)return false;
    if(!d->format_ready){
        d->channels=info.channel; d->rate=info.sample_rate;
        if(hal_audio_set_sample_rate(P.c.audio,d->rate,16,1)||hal_audio_set_out_mute(P.c.audio,false))return false;
        hal_audio_set_volume(P.c.audio,(uint8_t)s_volume()); d->format_ready=true;
        ESP_LOGI(TAG,"CITYFM_STREAM station=%u rate=%u channels=%u url=%s",d->station,d->rate,d->channels,STATIONS[d->station].url);
    }
    size_t samples=out.decoded_size/(2*info.channel);
    if(info.channel==2)for(size_t i=0;i<samples;++i)d->pcm[i]=(int16_t)(((int)d->pcm[2*i]+(int)d->pcm[2*i+1])/2);
    size_t mono=samples*2,written=0;
    if(hal_audio_write(P.c.audio,d->pcm,mono,&written)!=0||written!=mono){ESP_LOGW(TAG,"write failed got=%u/%u",(unsigned)written,(unsigned)mono);return false;}
    d->pcm_bytes+=(unsigned)mono; d->writes++; d->bad=0;
    if(!d->played){d->played=true;set_status(ST_PLAY,"正在播放");}
    return true;
}
static bool city_stream(unsigned station,unsigned generation) {
    const station_t *s=&STATIONS[station];
    esp_http_client_config_t cfg={};
    cfg.url=s->url; cfg.timeout_ms=7000; cfg.buffer_size=2048; cfg.buffer_size_tx=512;
    cfg.user_agent="AI-Passport-CityRadio/1.0"; cfg.keep_alive_enable=true;
    cfg.disable_auto_redirect=false; cfg.max_redirection_count=4;
    if(!strncmp(s->url,"https://",8))cfg.crt_bundle_attach=esp_crt_bundle_attach;
    set_status(ST_CONNECT,"正在连接");
    esp_http_client_handle_t client=esp_http_client_init(&cfg);
    if(!client){set_status(ST_ERROR,"HTTP内存不足");return false;}
    esp_http_client_set_header(client,"Icy-MetaData","0"); esp_http_client_set_header(client,"Accept","audio/mpeg,*/*");
    city_dec_t *d=calloc(1,sizeof *d); if(!d){esp_http_client_cleanup(client);return false;}
    d->station=station; d->generation=generation; d->started=esp_timer_get_time();
    do{
        if(esp_http_client_open(client,0)!=ESP_OK){ESP_LOGW(TAG,"open failed");break;}
        esp_http_client_fetch_headers(client); int status=esp_http_client_get_status_code(client);
        if(status<200||status>=300){ESP_LOGW(TAG,"HTTP %d",status);break;}
        set_status(ST_BUFFER,"正在缓冲");
        uint8_t chunk[512]; int empty=0;
        while(still_current(generation)&&!d->failed){
            int got=esp_http_client_read(client,(char*)chunk,sizeof chunk);
            if(got<0){ESP_LOGW(TAG,"read error");break;}
            if(got==0){if(++empty>3)break;vTaskDelay(pdMS_TO_TICKS(20));continue;}
            empty=0; d->received+=(unsigned)got; size_t pos=0,left=(size_t)got;
            while(left&&still_current(generation)&&!d->failed){
                size_t add=sizeof(d->input)-d->used; if(add>left)add=left;
                memcpy(d->input+d->used,chunk+pos,add); d->used+=add; pos+=add; left-=add;
                for(;;){
                    size_t skip=0,length=0;
                    while(d->used-skip>=4&&!(length=mp3_frame_bytes(d->input+skip)))skip++;
                    if(skip){d->used-=skip;memmove(d->input,d->input+skip,d->used);}
                    if(d->used<4||length>sizeof(d->input)||length==0||d->used<length)break;
                    if(!city_decode_frame(d)){d->failed=true;break;}
                    d->used-=length; memmove(d->input,d->input+length,d->used);
                }
            }
        }
    }while(false);
    ESP_LOGI(TAG,"CITYFM_STATS station=%u received=%u pcm_bytes=%u frames_written=%u elapsed_ms=%lld played=%d",
             station,d->received,d->pcm_bytes,d->writes,(long long)((esp_timer_get_time()-d->started)/1000),d->played);
    if(d->decoder)esp_mp3_dec_close(d->decoder);
    bool played=d->played; free(d);
    esp_http_client_close(client); esp_http_client_cleanup(client); return played;
}

static void city_task(void *arg) {
    (void)arg;
    if (!P.c.acquire_audio || !P.c.release_audio || !P.c.audio || !P.c.acquire_audio(P.c.user)) {
        set_status(ST_ERROR, "音频被占用");
        goto out;
    }
    P.owned = true;
    unsigned last = UINT32_MAX, failed = 0;
    while (atomic_load(&P.active)) {
        if (!atomic_load(&P.wanted)) {
            set_status(ST_PAUSE, "已暂停 · 按确定继续");
            vTaskDelay(pdMS_TO_TICKS(100));
            last = UINT32_MAX; failed = 0;
            continue;
        }
        unsigned station = atomic_load(&P.station) % (unsigned)ARRAY_LEN(STATIONS);
        unsigned generation = atomic_load(&P.generation);
        if (station != last) { last = station; failed = 0; }
        bool ok = city_stream(station, generation);
        if (!atomic_load(&P.active)) break;
        if (generation != atomic_load(&P.generation) || !atomic_load(&P.wanted)) continue;
        if (ok) {
            failed = 0; set_status(ST_RETRY, "信号中断 · 正在重连");
            for (unsigned i = 0; i < 12 && atomic_load(&P.active); ++i) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        failed++;
        if (failed >= 3) {
            atomic_store(&P.station, (station + 1) % (unsigned)ARRAY_LEN(STATIONS));
            atomic_fetch_add(&P.generation, 1);
            set_status(ST_RETRY, "连接失败 · 已自动换台");
            vTaskDelay(pdMS_TO_TICKS(1200));
            continue;
        }
        set_status(ST_ERROR, "连接失败 · 正在重试");
        for (unsigned i = 0; i < 25 && atomic_load(&P.active); ++i) vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (P.owned) {
        hal_audio_set_out_mute(P.c.audio, true);
        P.c.release_audio(P.c.user); P.owned = false;
    }
out: ;
    P.status = "已停止"; atomic_store(&P.state, ST_STOPPED);
    atomic_store(&P.active, false); P.task = NULL;
    vTaskDelete(NULL);
}

void cityfm_init(const app_plays_config_t *config) {
    if (!config) return;
    P.c = *config;
    atomic_store(&P.active, false); atomic_store(&P.wanted, false);
    atomic_store(&P.station, 0); atomic_store(&P.generation, 1);
    P.status = "准备就绪"; atomic_store(&P.state, ST_STOPPED);
}
void cityfm_start(void) {
    if (P.task) return;
    atomic_store(&P.station, 0); atomic_store(&P.generation, atomic_load(&P.generation) + 1);
    atomic_store(&P.active, true); atomic_store(&P.wanted, true);
    if (xTaskCreate(city_task, "city_radio", 7168, NULL, 6, &P.task) != pdPASS) {
        P.task = NULL; atomic_store(&P.active, false); set_status(ST_ERROR, "电台任务创建失败");
    }
}
void cityfm_stop(void) {
    atomic_store(&P.active, false); atomic_store(&P.wanted, false);
    atomic_fetch_add(&P.generation, 1);
    for (unsigned i = 0; i < 100 && P.task; ++i) vTaskDelay(pdMS_TO_TICKS(20));
}
void cityfm_leave(void) {
    atomic_store(&P.active, false); atomic_store(&P.wanted, false);
    atomic_fetch_add(&P.generation, 1);
}
void cityfm_key(int key) {
    if (!atomic_load(&P.active)) return;
    if (key == 0 || key == 1) {
        unsigned n = (unsigned)ARRAY_LEN(STATIONS);
        unsigned cur = atomic_load(&P.station);
        atomic_store(&P.station, key == 0 ? (cur + n - 1) % n : (cur + 1) % n);
        atomic_fetch_add(&P.generation, 1);
    } else if (key == 2) {
        bool want = !atomic_load(&P.wanted);
        atomic_store(&P.wanted, want); atomic_fetch_add(&P.generation, 1);
        if (!want) set_status(ST_PAUSE, "已暂停 · 按确定继续");
    }
}
void cityfm_snapshot(cityfm_view_t *v) {
    unsigned i = atomic_load(&P.station) % (unsigned)ARRAY_LEN(STATIONS);
    v->station = i; v->count = (unsigned)ARRAY_LEN(STATIONS); v->volume = s_volume();
    v->name = STATIONS[i].name; v->band = STATIONS[i].band; v->scope = STATIONS[i].scope;
    v->status = P.status ? P.status : "准备就绪";
    v->playing = atomic_load(&P.state) == ST_PLAY;
}

// ---- Small native LVGL screen; app worker calls these under the LVGL lock. ----
static struct { lv_obj_t *screen, *previous, *station, *status, *scope, *volume, *pulse; unsigned station_i; } U;
static const uint32_t colors[] = {0xF6C453, 0x69D8C4, 0x8AB4FF, 0xFF9B73};
void ui_cityfm_open(void) {
    if (U.screen) return;
    U.previous = lv_screen_active(); U.screen = ui_theme_screen(); U.station_i = UINT32_MAX;
    ui_theme_text(U.screen, "城市之声", 14, 17, 170, &ui_font_title, UI_ACCENT);
    U.scope = ui_theme_text(U.screen, "本地电台", 14, 59, 212, &ui_font_body, UI_GOLD);
    U.station = ui_theme_text(U.screen, "", 14, 98, 212, &ui_font_title, UI_INK);
    lv_label_set_long_mode(U.station, LV_LABEL_LONG_MODE_WRAP);
    U.pulse = ui_theme_panel(U.screen, 14, 157, 212, 72, true);
    ui_theme_text(U.screen, "LIVE · 网络直连", 14, 168, 186, &ui_font_caption, colors[0]);
    U.volume = ui_theme_text(U.screen, "", 120, 168, 92, &ui_font_caption, UI_INK);
    lv_obj_set_style_text_align(U.volume, LV_TEXT_ALIGN_RIGHT, 0);
    U.status = ui_theme_text(U.screen, "正在准备", 14, 244, 212, &ui_font_body, UI_ACCENT);
    ui_theme_text(U.screen, "上下换台 · OK播放 · 长按返回", 14, 298, 212, &ui_font_caption, UI_INK);
    lv_screen_load(U.screen);
}
void ui_cityfm_close(void) {
    if (!U.screen) return;
    lv_screen_load(U.previous); lv_obj_delete(U.screen); U.screen = NULL;
    U.station = U.status = U.scope = U.volume = U.pulse = NULL;
}
void ui_cityfm_update(void) {
    if (!U.screen) return;
    cityfm_view_t v; cityfm_snapshot(&v);
    if (U.station_i != v.station) {
        U.station_i = v.station;
        lv_label_set_text_fmt(U.station, "%s\n%s", v.name, v.band);
        lv_label_set_text(U.scope, v.scope);
        lv_obj_set_style_text_color(U.scope, lv_color_hex(v.station == 0 ? UI_GOLD : colors[1]), 0);
        lv_obj_set_style_bg_color(U.pulse, lv_color_hex(colors[v.station % ARRAY_LEN(colors)]), 0);
    }
    lv_label_set_text(U.status, v.status);
    lv_label_set_text_fmt(U.volume, "音量 %u%%", v.volume);
}
