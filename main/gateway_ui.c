#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "gateway.h"
#include "display.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "gateway_font.h"

enum { SYSTEM, LIST, DETAIL, RAW, PAGE_COUNT };
enum { BG=0x08121e, CARD=0x14283b, WHITE=0xf2f7fc, MUTED=0x9eb6cd,
       AQUA=0x44e5e2, GREEN=0x66efa5, AMBER=0xffbc54, DARK=0x052334 };
enum { GO_LIST, GO_SYSTEM, PREV, NEXT, FIRST, SECOND, GO_RAW, BACK };

static QueueHandle_t snapshots;
static registry_t view;
static int screen, page, selected;
static lv_obj_t *pages[PAGE_COUNT], *summary, *uptime, *heap, *heading, *empty;
static lv_obj_t *rows[2], *types[2], *values[2], *states[2], *addresses[2], *arrows[2];
static lv_obj_t *axis_labels[4];
static lv_obj_t *title, *metric, *trend, *chart, *other, *raw_button;
static lv_obj_t *raw_mac, *raw_state, *raw_values[3];
static lv_chart_series_t *series;
static lv_coord_t points[HISTORY_LENGTH];
static lv_disp_draw_buf_t draw_buf;
static lv_disp_drv_t driver;
static lv_color_t pixels[240*8];
static lv_indev_drv_t input;
static lv_indev_t *pointer;

void gateway_ui_publish(const registry_t *snapshot)
{
    xQueueOverwrite(snapshots,snapshot);
}

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *colors)
{
    display_region(a->x1,a->y1,lv_area_get_width(a),lv_area_get_height(a),colors);
    lv_disp_flush_ready(drv);
}

static void show(lv_obj_t *obj, bool visible)
{
    if (visible) lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);
}

static void place(lv_obj_t *obj, int x, int y, int w, int h, int color)
{
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj,x,y);
    lv_obj_set_size(obj,w,h);
    if (color>=0) {
        lv_obj_set_style_bg_color(obj,lv_color_hex(color),0);
        lv_obj_set_style_bg_opa(obj,LV_OPA_COVER,0);
        lv_obj_set_style_radius(obj,12,0);
    }
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const char *s, int color)
{
    lv_obj_t *l=lv_label_create(parent);
    place(l,x,y,width,19,-1);
    lv_obj_set_style_text_font(l,&ui_font,0);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_text_color(l,lv_color_hex(color),0);
    lv_label_set_long_mode(l,LV_LABEL_LONG_CLIP);
    lv_label_set_text(l,s);
    return l;
}

static void update(lv_obj_t *l, const char *s, int color)
{
    if (strcmp(lv_label_get_text(l),s)) lv_label_set_text(l,s);
    lv_color_t c=lv_color_hex(color);
    if (lv_obj_get_style_text_color(l,0).full!=c.full)
        lv_obj_set_style_text_color(l,c,0);
}

static void refresh(void);
static void navigate(int action)
{
    int dest=screen;
    int count=(view.count+1)/2;
    switch (action) {
    case GO_LIST: dest=LIST; break;
    case GO_SYSTEM: dest=SYSTEM; break;
    case PREV: case NEXT:
        if (count>1) page=(page+count+(action==NEXT?1:-1))%count;
        break;
    case FIRST: case SECOND: {
        unsigned i=page*2+action-FIRST;
        if (i>=view.count) return;
        selected=i;
        dest=DETAIL;
        break;
    }
    case GO_RAW:
        if (view.nodes[selected].type==NODE_ENV) dest=RAW;
        break;
    case BACK: if (screen>SYSTEM) dest=screen-1; break;
    }
    bool forward=dest>screen;
    screen=dest;
    refresh();
    if (lv_scr_act()!=pages[dest])
        lv_scr_load_anim(pages[dest],forward?LV_SCR_LOAD_ANIM_MOVE_LEFT:LV_SCR_LOAD_ANIM_MOVE_RIGHT,
                         140,0,false);
    ESP_LOGI("ui","screen=%d list=%d node=%d",screen,page,selected);
}

static void click(lv_event_t *e)
{
    navigate((int)(intptr_t)lv_event_get_user_data(e));
}

static lv_obj_t *button(lv_obj_t *parent,int x,int y,int w,int h,const char *s,int action)
{
    lv_obj_t *b=lv_btn_create(parent);
    place(b,x,y,w,h,s?AQUA:CARD);
    lv_obj_set_style_bg_color(b,lv_color_hex(MUTED),LV_STATE_PRESSED);
    lv_obj_add_event_cb(b,click,LV_EVENT_CLICKED,(void *)(intptr_t)action);
    if (s) label(b,0,(h-18)/2,w,s,DARK);
    return b;
}

static void create_pages(void)
{
    pages[SYSTEM]=lv_scr_act();
    for (int i=0;i<PAGE_COUNT;i++) {
        if (i) pages[i]=lv_obj_create(NULL);
        lv_obj_clear_flag(pages[i],LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(pages[i],lv_color_hex(BG),0);
        lv_obj_set_style_bg_opa(pages[i],LV_OPA_COVER,0);
    }
    lv_obj_t *p=pages[SYSTEM];
    uint8_t mac[6];
    char buf[40];
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA,mac));
    snprintf(buf,sizeof buf,MACSTR,MAC2STR(mac));
    label(p,0,15,240,"网关系统",WHITE);
    label(p,0,39,240,buf,MUTED);
    lv_obj_t *card=lv_obj_create(p);
    place(card,28,63,184,51,CARD);
    summary=label(card,0,5,184,"",GREEN);
    snprintf(buf,sizeof buf,"ESP-NOW  信道 %d",CONFIG_PARTICLE_CHANNEL);
    label(card,0,27,184,buf,AQUA);
    uptime=label(p,0,122,240,"",WHITE);
    heap=label(p,0,146,240,"",MUTED);
    button(p,58,176,124,36,"节点列表 >",GO_LIST);

    p=pages[LIST];
    heading=label(p,0,15,240,"",WHITE);
    empty=label(p,0,97,240,"等待节点注册",MUTED);
    for (int i=0;i<2;i++) {
        lv_obj_t *row=button(p,30,45+i*61,180,55,NULL,FIRST+i);
        rows[i]=row;
        types[i]=label(row,7,6,68,"",WHITE);
        values[i]=label(row,78,6,30,"",AQUA);
        states[i]=label(row,111,6,40,"",GREEN);
        label(row,152,6,20,">",AQUA);
        addresses[i]=label(row,0,29,180,"",MUTED);
    }
    arrows[0]=button(p,42,174,36,31,"<",PREV);
    arrows[1]=button(p,162,174,36,31,">",NEXT);
    button(p,82,174,76,35,"系统",GO_SYSTEM);

    p=pages[DETAIL];
    title=label(p,0,10,240,"",MUTED);
    metric=label(p,0,33,240,"",WHITE);
    trend=label(p,0,55,240,"",GREEN);
    chart=lv_chart_create(p);
    place(chart,47,80,157,66,CARD);
    lv_obj_clear_flag(chart,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(chart,4,0);
    lv_obj_set_style_line_color(chart,lv_color_hex(0x2a465c),LV_PART_MAIN);
    lv_obj_set_style_line_width(chart,1,LV_PART_MAIN);
    lv_obj_set_style_line_width(chart,2,LV_PART_ITEMS);
    lv_obj_set_style_size(chart,0,LV_PART_INDICATOR);
    lv_chart_set_type(chart,LV_CHART_TYPE_LINE);
    lv_chart_set_range(chart,LV_CHART_AXIS_PRIMARY_Y,0,100);
    lv_chart_set_point_count(chart,HISTORY_LENGTH);
    lv_chart_set_div_line_count(chart,3,4);
    series=lv_chart_add_series(chart,lv_color_hex(AQUA),LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_ext_y_array(chart,series,points);
    axis_labels[0]=label(p,14,74,31,"100",MUTED);
    axis_labels[1]=label(p,22,133,22,"0",MUTED);
    axis_labels[2]=label(p,37,149,64,"-30秒",MUTED);
    axis_labels[3]=label(p,152,149,60,"现在",MUTED);
    other=label(p,0,103,240,"",WHITE);
    raw_button=button(p,114,174,82,34,"原始数据",GO_RAW);
    button(p,44,174,66,34,"列表",BACK);

    p=pages[RAW];
    label(p,0,15,240,"原始数据",WHITE);
    raw_mac=label(p,0,39,240,"",MUTED);
    raw_state=label(p,0,62,240,"",GREEN);
    card=lv_obj_create(p);
    place(card,29,86,182,82,CARD);
    const char *channels[]={"红光","红外","绿光"};
    for (int i=0;i<3;i++) {
        label(card,13,7+i*25,62,channels[i],MUTED);
        raw_values[i]=label(card,89,7+i*25,78,"--",WHITE);
    }
    button(p,58,177,124,34,"< 节点信息",BACK);
}

static const char *kind(const node_t *n)
{
    if (n->received && n->sample.magic[1]=='D') return "环境演示";
    return n->type==NODE_ENV ? "环境采集" : "生理监测";
}

static bool current(const node_t *n)
{
    return n->online && n->received && n->sample.valid &&
           xTaskGetTickCount()-n->last_data<pdMS_TO_TICKS(1500);
}

static void refresh(void)
{
    char buf[64];
    if (screen==SYSTEM) {
        int online=0;
        for (unsigned i=0;i<view.count;i++) online+=view.nodes[i].online;
        snprintf(buf,sizeof buf,"在线 %d / %u",online,view.count);
        update(summary,buf,GREEN);
        unsigned sec=pdTICKS_TO_MS(xTaskGetTickCount())/1000;
        snprintf(buf,sizeof buf,"运行 %02u:%02u:%02u",sec/3600,sec/60%60,sec%60);
        update(uptime,buf,WHITE);
        snprintf(buf,sizeof buf,"可用内存 %u KB",(unsigned)esp_get_free_heap_size()/1024);
        update(heap,buf,MUTED);
        return;
    }
    if (screen==LIST) {
        snprintf(buf,sizeof buf,"节点 %d/%u",page+1,view.count?(view.count+1)/2:1);
        update(heading,buf,WHITE);
        show(empty,!view.count);
        for (int i=0;i<2;i++) {
            unsigned k=page*2+i;
            show(arrows[i],view.count>2);
            show(rows[i],k<view.count);
            if (k>=view.count) continue;
            const node_t *n=&view.nodes[k];
            update(types[i],kind(n),WHITE);
            update(states[i],n->online?"在线":"离线",n->online?GREEN:MUTED);
            snprintf(buf,sizeof buf,MACSTR,MAC2STR(n->mac));
            update(addresses[i],buf,MUTED);
            if (current(n) && n->sample.index.state==INDEX_READY)
                snprintf(buf,sizeof buf,"%u",n->sample.index.value);
            else strcpy(buf,"--");
            update(values[i],buf,AQUA);
        }
        return;
    }
    const node_t *n=&view.nodes[selected];
    bool valid=current(n);
    const char *status=!n->online?"离线":!n->received?"等待数据":
                       !n->sample.valid?"采集故障":!valid?"数据超时":"在线";
    if (screen==RAW) {
        snprintf(buf,sizeof buf,MACSTR,MAC2STR(n->mac));
        update(raw_mac,buf,MUTED);
        if (valid && n->sample.magic[1]=='D') status="演示数据";
        update(raw_state,status,valid?GREEN:AMBER);
        uint32_t v[]={n->sample.red,n->sample.ir,n->sample.green};
        for (int i=0;i<3;i++) {
            if (valid) snprintf(buf,sizeof buf,"%lu",(unsigned long)v[i]);
            else strcpy(buf,"--");
            update(raw_values[i],buf,WHITE);
        }
        return;
    }
    update(title,kind(n),MUTED);
    bool env=n->type==NODE_ENV;
    show(chart,env);
    for (int i=0;i<4;i++) show(axis_labels[i],env);
    show(raw_button,env);
    show(other,!env);
    if (!env) {
        update(metric,n->online?"在线":"离线",n->online?GREEN:MUTED);
        snprintf(buf,sizeof buf,"运行 %lu 秒",(unsigned long)n->uptime/1000);
        update(trend,buf,WHITE);
        snprintf(buf,sizeof buf,MACSTR,MAC2STR(n->mac));
        update(other,buf,WHITE);
        return;
    }
    const smoke_index_t *idx=&n->sample.index;
    if (valid && idx->state==INDEX_READY) {
        snprintf(buf,sizeof buf,"烟雾指数  %u / 100",idx->value);
        update(metric,buf,WHITE);
        update(trend,idx->trend==TREND_RISING?"上升":idx->trend==TREND_FALLING?"下降":"平稳",
               idx->trend==TREND_RISING?AMBER:GREEN);
    } else {
        update(metric,"烟雾指数  --",WHITE);
        update(trend,!valid?status:idx->state==INDEX_BASELINE?"建立基线":"指数不可用",AMBER);
    }
    for (int i=0;i<HISTORY_LENGTH;i++)
        points[i]=valid && n->history[i]<=100 ? n->history[i] : LV_CHART_POINT_NONE;
    lv_chart_refresh(chart);
}

static void swipe(lv_dir_t dir)
{
    if (dir==LV_DIR_RIGHT) navigate(BACK);
    else if (dir==LV_DIR_LEFT && screen==SYSTEM) navigate(GO_LIST);
    else if (dir==LV_DIR_LEFT && screen==DETAIL) navigate(GO_RAW);
    else if (screen==LIST && dir==LV_DIR_TOP) navigate(NEXT);
    else if (screen==LIST && dir==LV_DIR_BOTTOM) navigate(PREV);
}
static i2c_master_dev_handle_t touch;
static void touch_irq(void *arg)
{
    BaseType_t wake=pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg,&wake);
    if (wake) portYIELD_FROM_ISR();
}

static void touch_init(void)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t cfg={
        .i2c_port=I2C_NUM_0,.clk_source=I2C_CLK_SRC_DEFAULT,
        .sda_io_num=6,.scl_io_num=7,.glitch_ignore_cnt=7,
        .flags.enable_internal_pullup=true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg,&bus));
    i2c_device_config_t dev={
        .device_address=0x15,.dev_addr_length=I2C_ADDR_BIT_LEN_7,.scl_speed_hz=400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus,&dev,&touch));
    gpio_set_direction(13,GPIO_MODE_OUTPUT);
    gpio_set_level(13,0);
    vTaskDelay(pdMS_TO_TICKS(30));
    gpio_set_level(13,1);
    vTaskDelay(pdMS_TO_TICKS(200));
    uint8_t reg=0xa7,id=0;
    if (i2c_master_transmit_receive(touch,&reg,1,&id,1,50)==ESP_OK)
        ESP_LOGI("ui","Touch chip ID 0x%02x",id);
    else ESP_LOGW("ui","Touch ID not available, waiting for interrupt");
    gpio_config_t irq={.pin_bit_mask=1ULL<<5,.mode=GPIO_MODE_INPUT,
                       .pull_up_en=GPIO_PULLUP_ENABLE,.intr_type=GPIO_INTR_NEGEDGE};
    ESP_ERROR_CHECK(gpio_config(&irq));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(5,touch_irq,xTaskGetCurrentTaskHandle()));
}

// Read contact positions on interrupt. Some CST816 variants only report the
// release event, so also accept the controller's final gesture code.
static lv_point_t origin, last;
static bool tracking, down, release_pending;
static TickType_t touched;

static void read_pointer(lv_indev_drv_t *drv,lv_indev_data_t *data)
{
    (void)drv;
    data->point=origin;
    data->state=down?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
    if (release_pending) {
        release_pending=false;
        down=false;
        data->continue_reading=true;
    }
}

static void finish_touch(uint8_t code)
{
    int dx=last.x-origin.x, dy=last.y-origin.y;
    lv_dir_t dir=LV_DIR_NONE;
    if (abs(dx)>=34 || abs(dy)>=34)
        dir=abs(dx)>abs(dy)?(dx<0?LV_DIR_LEFT:LV_DIR_RIGHT):(dy<0?LV_DIR_TOP:LV_DIR_BOTTOM);
    else if (code>=1 && code<=4) {
        const lv_dir_t gestures[]={LV_DIR_NONE,LV_DIR_TOP,LV_DIR_BOTTOM,LV_DIR_LEFT,LV_DIR_RIGHT};
        dir=gestures[code];
    }
    tracking=false;
    if (dir!=LV_DIR_NONE) {
        lv_indev_wait_release(pointer);
        down=false;
        release_pending=false;
        swipe(dir);
    } else {
        // Synthesize a press then a release for short taps between refreshes.
        down=true;
        release_pending=true;
    }
}

static void poll_touch(bool irq)
{
    TickType_t now=xTaskGetTickCount();
    if (irq) {
        uint8_t reg=1,b[6];
        if (i2c_master_transmit_receive(touch,&reg,1,b,sizeof b,30)==ESP_OK) {
            int x=((b[2]&15)<<8)|b[3], y=((b[4]&15)<<8)|b[5];
            if (x<240 && y<240) {
                last=(lv_point_t){x,y};
                if (!tracking) origin=last;
                tracking=true;
                touched=now;
                if (!b[1] || (b[2]>>6)==1) finish_touch(b[0]);
                else down=true;
            }
        }
    }
    if (tracking && now-touched>pdMS_TO_TICKS(160)) finish_touch(0);
}

static void ui_task(void *arg)
{
    touch_init();
    lv_init();
    lv_disp_draw_buf_init(&draw_buf,pixels,NULL,240*8);
    lv_disp_drv_init(&driver);
    driver.hor_res=240;
    driver.ver_res=240;
    driver.flush_cb=flush;
    driver.draw_buf=&draw_buf;
    lv_disp_drv_register(&driver);
    lv_indev_drv_init(&input);
    input.type=LV_INDEV_TYPE_POINTER;
    input.read_cb=read_pointer;
    pointer=lv_indev_drv_register(&input);
    create_pages();
    refresh();
    ESP_LOGI("ui","LVGL %d.%d.%d ready",LVGL_VERSION_MAJOR,LVGL_VERSION_MINOR,LVGL_VERSION_PATCH);
    TickType_t tick=xTaskGetTickCount(), refreshed=tick;
    for (;;) {
        bool irq=ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(10));
        TickType_t now=xTaskGetTickCount();
        lv_tick_inc(pdTICKS_TO_MS(now-tick));
        tick=now;
        xQueueReceive(snapshots,&view,0);
        poll_touch(irq);
        if (now-refreshed>=pdMS_TO_TICKS(screen>=DETAIL?200:500)) {
            refresh();
            refreshed=now;
        }
        lv_timer_handler();
    }
}

void gateway_ui_start(void)
{
    snapshots=xQueueCreate(1,sizeof(registry_t));
    ESP_ERROR_CHECK(snapshots?ESP_OK:ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(ui_task,"gateway_ui",9216,NULL,3,NULL)==pdPASS?ESP_OK:ESP_ERR_NO_MEM);
}
