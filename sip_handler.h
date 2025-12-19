#ifndef SIP_HANDLER_H
#define SIP_HANDLER_H

#include "common.h"
#include "user_manager.h"
#include "call_manager.h"

// 异步处理所需的注册事件数据结构体
typedef struct async_register_data {
    coroutine_data_t *data;
    nua_event_t event;
    int status;
    char *phrase;  // 复制的phrase
    nua_t *nua;
    nua_handle_t *nh;  // 需要增加引用计数
    sip_t *sip;  // 复制的SIP消息
    tagi_t *tags;  // 复制的标签
} async_register_data_t;

// 异步处理所需的呼叫事件数据结构体
typedef struct async_call_data {
    coroutine_data_t *data;
    nua_event_t event;
    int status;
    char *phrase;  // 复制的phrase
    nua_t *nua;
    nua_handle_t *nh;  // 需要增加引用计数
    sip_t *sip;  // 复制的SIP消息
    tagi_t *tags;  // 复制的标签
} async_call_data_t;

// 注册事件协程处理函数
concurrencpp::result<void> process_register_event_async(coroutine_data_t *data, 
                                   nua_event_t event, 
                                   int status, 
                                   char const *phrase, 
                                   nua_t *nua, 
                                   nua_handle_t *nh, 
                                   sip_t const *sip, 
                                   tagi_t tags[]);

// 注册事件处理函数
void process_register_event(coroutine_data_t *data, 
                                   nua_event_t event, 
                                   int status, 
                                   char const *phrase, 
                                   nua_t *nua, 
                                   nua_handle_t *nh, 
                                   sip_t const *sip, 
                                   tagi_t tags[]);

// 从SDP中提取RTP信息
bool extract_rtp_info(const char *sdp, struct sockaddr_in *rtp_addr);

// 呼叫事件协程处理函数
concurrencpp::result<void> process_call_event_async(coroutine_data_t *data, 
                              nua_event_t event, 
                              int status, 
                              char const *phrase, 
                              nua_t *nua, 
                              nua_handle_t *nh, 
                              sip_t const *sip, 
                              tagi_t tags[]);

// 呼叫事件处理函数
void process_call_event(coroutine_data_t *data, 
                               nua_event_t event, 
                               int status, 
                               char const *phrase, 
                               nua_t *nua, 
                               nua_handle_t *nh, 
                               sip_t const *sip, 
                               tagi_t tags[]);

// NUA回调函数
void nua_callback(nua_event_t event,
