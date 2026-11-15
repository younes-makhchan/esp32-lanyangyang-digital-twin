#include "skeleton_voice.h"
#include "ci1302_wire.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#ifndef SKELETON_VOICE_TX
#define SKELETON_VOICE_TX 37
#endif
#ifndef SKELETON_VOICE_RX
#define SKELETON_VOICE_RX 36
#endif
#define VOICE_UART UART_NUM_2
static const char *TAG="skeleton_voice";
extern const uint8_t default_wav_start[] asm("_binary_Skeleton_wav_start");
extern const uint8_t default_wav_end[] asm("_binary_Skeleton_wav_end");
static const uint8_t *default_pcm;
static size_t default_pcm_len;
static SemaphoreHandle_t mutex;
static sk_voice_state_t state={.auto_enabled=true,.volume=7};
static ci_parser_t parser;
static uint8_t tx[1040];
static uint8_t *uploaded;
static const uint8_t *pcm;
static size_t pcm_len,position;
static uint32_t credit;
static bool start_requested,stop_requested,off_requested,active,previous_active,pending_trigger,volume_dirty;
static uint8_t sent_volume;
static bool previous_off;
static int64_t stage_due,deadline,last_progress,last_rx,last_probe;
static int phase; /* 0 idle, 1 stop settling, 2 streaming, 3 draining, 4 stopping */
/* Called with mutex held. Publish the new value only after durable storage succeeds. */
static esp_err_t volume_save(uint8_t volume){
 if(state.volume==volume)return ESP_OK;
 nvs_handle_t handle;
 esp_err_t err=nvs_open("skeleton",NVS_READWRITE,&handle);
 if(err!=ESP_OK)return err;
 err=nvs_set_u8(handle,"voice_volume",volume);
 if(err==ESP_OK)err=nvs_commit(handle);
 nvs_close(handle);
 if(err==ESP_OK){state.volume=volume;volume_dirty=true;state.volume_confirmed=false;}
 return err;
}
static int64_t millis(void){return esp_timer_get_time()/1000;}
static bool send_frame(uint16_t cmd,const uint8_t *data,size_t size){
 size_t n=ci_pack(tx,sizeof(tx),cmd,data,size);
 return n && uart_write_bytes(VOICE_UART,tx,n)==(int)n && uart_wait_tx_done(VOICE_UART,pdMS_TO_TICKS(100))==ESP_OK;
}
static void phase_set(int value,const char *name){phase=value;snprintf(state.phase,sizeof(state.phase),"%s",name);}
static void finish(bool success,const char *reason){
 if(success)state.completed++;else if(reason){state.failed++;snprintf(state.error,sizeof(state.error),"%s",reason);}
 state.busy=false;start_requested=false;credit=0;phase_set(0,success?"completed":reason?"error":"stopped");
 ESP_LOGI(TAG,"Playback %s: sent=%lu/%lu requests=%lu",state.phase,(unsigned long)state.sent_bytes,(unsigned long)state.pcm_bytes,(unsigned long)state.requests);
}
static void received(uint16_t cmd,const uint8_t *data,size_t len,void *ctx){
 (void)ctx;state.rx_frames++;last_rx=millis();
 if(cmd==0x0601){
  if(state.busy)finish(false,"Voice chip restarted");
  state.ready=true;volume_dirty=true;state.volume_confirmed=false;
  size_t n=len<sizeof(state.firmware)-1?len:sizeof(state.firmware)-1;
  for(size_t i=0;i<n;++i)state.firmware[i]=(data[i]>=32&&data[i]<=126)?data[i]:' ';
  state.firmware[n]=0;state.error[0]=0;phase_set(0,"idle");
  ESP_LOGI(TAG,"CI1302 ready: %s",state.firmware);
 }else if(cmd==0x0801 && len==3){
  uint16_t ack=data[0]|((uint16_t)data[1]<<8);
  if(ack==0x0117){state.volume_confirmed=data[2]==1 && sent_volume==state.volume;if(data[2]!=1)snprintf(state.error,sizeof(state.error),"Volume command rejected");}
  if(data[2]!=1 && state.busy && (ack==0x0201||ack==0x020b||ack==0x020c))finish(false,"Playback command rejected");
  if(ack==0x0204 && phase==4){if(data[2]==1)finish(false,NULL);else finish(false,"Stop command rejected");}
 }else if(cmd==0x020a && phase==2){
  if(len!=4){finish(false,"Invalid flow-control reply");return;}
  credit=(uint32_t)data[0]|((uint32_t)data[1]<<8)|((uint32_t)data[2]<<16)|((uint32_t)data[3]<<24);
  if(credit>65536){finish(false,"Invalid flow-control credit");return;}
  state.requests++;last_progress=millis();
 }else if(cmd==0x020d||cmd==0x0208){
  if(phase==3)finish(true,NULL);
  else if(phase==2)finish(false,"Chip ended playback early");
  else if(phase==4)finish(false,NULL);
 }else if(cmd==0x0602){state.ready=false;finish(false,"Voice chip reported an error");}
}
static void voice_task(void *arg){
 (void)arg;uint8_t rx[256];int reset_count=0;int64_t reset_due=millis()+200;
 for(;;){
  int count=uart_read_bytes(VOICE_UART,rx,sizeof(rx),pdMS_TO_TICKS(10));
  int64_t now=millis();
  xSemaphoreTake(mutex,portMAX_DELAY);
  if(parser.used && now-last_rx>250)parser.used=0;
  if(count>0){ci_feed(&parser,rx,count,received,NULL);last_rx=now;}
  state.bad_frames=parser.bad_frames;
  if(!state.ready && reset_count<3 && now>=reset_due){
   send_frame(0x0603,NULL,0);reset_count++;reset_due=now+3000;
   ESP_LOGI(TAG,"Waiting for CI1302 ready, reset attempt %d/3",reset_count);
  }
  if(!state.ready && reset_count==3 && now>=reset_due && !state.error[0])snprintf(state.error,sizeof(state.error),"No CI1302 ready response");
  if(state.ready && !state.busy && now-last_probe>=5000)volume_dirty=true;
  if(state.ready && volume_dirty){
   sent_volume=state.volume;state.volume_confirmed=false;
   if(!send_frame(0x0117,&sent_volume,1))snprintf(state.error,sizeof(state.error),"UART volume write failed");
   volume_dirty=false;last_probe=now;
  }
  if(active && !previous_active && state.auto_enabled)pending_trigger=true;
  if(!active||!state.auto_enabled)pending_trigger=false;
  previous_active=active;
  if(pending_trigger && state.ready){
   if(!state.busy){state.busy=true;start_requested=true;phase_set(0,"queued");}
   pending_trigger=false; // A manual playback already in progress counts; never overlap.
  }
  if(off_requested){pending_trigger=false;off_requested=false;if(state.busy)stop_requested=true;}
  if(stop_requested){
   stop_requested=false;start_requested=false;credit=0;
   if(state.ready && send_frame(0x0204,NULL,0)){state.busy=true;phase_set(4,"stopping");stage_due=now+1500;}
   else finish(false,"Stop command not delivered");
  }else if(start_requested){
   start_requested=false;state.error[0]=0;position=0;credit=0;state.sent_bytes=0;state.requests=0;state.plays++;
   if(!send_frame(0x0204,NULL,0))finish(false,"UART start write failed");
   else {phase_set(1,"starting");stage_due=now+300;deadline=now+pcm_len/32+10000;}
  }
  if(phase==1 && now>=stage_due){
   if(!send_frame(0x0201,NULL,0))finish(false,"UART start write failed");
   else {phase_set(2,"streaming");last_progress=now;}
  }
  if(phase==2 && credit>=2){
   size_t n=pcm_len-position;if(n>1024)n=1024;if(n>credit)n=credit;n&=~(size_t)1;
   if(n && send_frame(0x020b,pcm+position,n)){position+=n;credit-=n;state.sent_bytes=position;last_progress=now;}
   else if(n)finish(false,"UART audio write failed");
   if(phase==2 && position==pcm_len){
    if(!send_frame(0x020c,NULL,0))finish(false,"UART end write failed");else phase_set(3,"draining");
   }
  }
  if((phase==2 && now-last_progress>3000)||((phase==2||phase==3)&&now>deadline)){
   send_frame(0x0204,NULL,0);finish(false,"Playback response timeout");
  }
  if(phase==4 && now>=stage_due)finish(false,"Stop response timeout");
  xSemaphoreGive(mutex);
  vTaskDelay(pdMS_TO_TICKS(1));
 }
}
esp_err_t sk_voice_init(void){
 mutex=xSemaphoreCreateMutex();if(!mutex)return ESP_ERR_NO_MEM;
 nvs_handle_t handle;uint8_t saved=0;
 esp_err_t load_err=nvs_open("skeleton",NVS_READONLY,&handle);
 if(load_err==ESP_OK){load_err=nvs_get_u8(handle,"voice_volume",&saved);nvs_close(handle);}
 if(load_err==ESP_OK && saved>=1 && saved<=7)state.volume=saved;
 else if(load_err!=ESP_ERR_NVS_NOT_FOUND)ESP_LOGW(TAG,"Invalid/unreadable saved volume (%s), using 100%%",esp_err_to_name(load_err));
 if(!ci_wav_pcm(default_wav_start,default_wav_end-default_wav_start,&default_pcm,&default_pcm_len)){
  snprintf(state.error,sizeof(state.error),"Invalid embedded Skeleton.wav");
  return ESP_ERR_INVALID_ARG;
 }
 pcm=default_pcm;pcm_len=default_pcm_len;state.pcm_bytes=pcm_len;
 snprintf(state.source,sizeof(state.source),"demo");phase_set(0,"initializing");
 if(uart_is_driver_installed(VOICE_UART))return ESP_ERR_INVALID_STATE;
 uart_config_t cfg={.baud_rate=921600,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,.stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
 esp_err_t err=uart_param_config(VOICE_UART,&cfg);
 if(err==ESP_OK)err=uart_set_pin(VOICE_UART,SKELETON_VOICE_TX,SKELETON_VOICE_RX,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE);
 if(err==ESP_OK)err=uart_driver_install(VOICE_UART,4096,2048,0,NULL,0);
 if(err!=ESP_OK){snprintf(state.error,sizeof(state.error),"UART init failed");return err;}
 state.initialized=true;
 if(xTaskCreate(voice_task,"ci1302_voice",4096,NULL,6,NULL)!=pdPASS){state.initialized=false;uart_driver_delete(VOICE_UART);return ESP_ERR_NO_MEM;}
 ESP_LOGI(TAG,"CI1302 UART2 TX=GPIO%d RX=GPIO%d 921600; demo=%u bytes",SKELETON_VOICE_TX,SKELETON_VOICE_RX,(unsigned)pcm_len);
 return ESP_OK;
}
void sk_voice_get(sk_voice_state_t *out){if(!mutex){*out=state;return;}xSemaphoreTake(mutex,portMAX_DELAY);*out=state;xSemaphoreGive(mutex);}
esp_err_t sk_voice_play(void){
 if(!mutex)return ESP_ERR_INVALID_STATE;
 xSemaphoreTake(mutex,portMAX_DELAY);
 esp_err_t err=(!state.initialized||!state.ready)?ESP_ERR_INVALID_STATE:state.busy?ESP_ERR_NOT_FINISHED:ESP_OK;
 if(err==ESP_OK){state.busy=true;start_requested=true;phase_set(0,"queued");}
 xSemaphoreGive(mutex);return err;
}
void sk_voice_stop(void){if(!mutex)return;xSemaphoreTake(mutex,portMAX_DELAY);stop_requested=true;pending_trigger=false;xSemaphoreGive(mutex);}
void sk_voice_trigger(bool value,bool off){if(!mutex)return;xSemaphoreTake(mutex,portMAX_DELAY);active=value;if(off&&!previous_off)off_requested=true;previous_off=off;xSemaphoreGive(mutex);}
esp_err_t sk_voice_config(bool automatic,uint8_t volume){
 if(!mutex||volume<1||volume>7)return ESP_ERR_INVALID_ARG;
 xSemaphoreTake(mutex,portMAX_DELAY);
 esp_err_t err=volume_save(volume);
 if(err==ESP_OK)state.auto_enabled=automatic;
 xSemaphoreGive(mutex);return err;
}
esp_err_t sk_voice_upload(uint8_t *wav,size_t size){
 const uint8_t *samples;size_t length;
 if(!mutex||!ci_wav_pcm(wav,size,&samples,&length))return ESP_ERR_INVALID_ARG;
 xSemaphoreTake(mutex,portMAX_DELAY);
 if(state.busy){xSemaphoreGive(mutex);return ESP_ERR_NOT_FINISHED;}
 free(uploaded);uploaded=wav;pcm=samples;pcm_len=length;state.pcm_bytes=length;state.sent_bytes=0;
 snprintf(state.source,sizeof(state.source),"upload");xSemaphoreGive(mutex);return ESP_OK;
}

esp_err_t sk_voice_demo(void){
 if(!mutex||!default_pcm)return ESP_ERR_INVALID_STATE;
 xSemaphoreTake(mutex,portMAX_DELAY);
 if(state.busy){xSemaphoreGive(mutex);return ESP_ERR_NOT_FINISHED;}
 free(uploaded);uploaded=NULL;pcm=default_pcm;pcm_len=default_pcm_len;
 state.pcm_bytes=pcm_len;state.sent_bytes=0;snprintf(state.source,sizeof(state.source),"demo");
 xSemaphoreGive(mutex);return ESP_OK;
}

esp_err_t sk_voice_volume(uint8_t volume){
 if(!mutex||volume<1||volume>7)return ESP_ERR_INVALID_ARG;
 xSemaphoreTake(mutex,portMAX_DELAY);
 esp_err_t err=volume_save(volume);
 xSemaphoreGive(mutex);return err;
}
