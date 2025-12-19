#include "sip_handler.h"

// 注册事件协程处理函数 - 在concurrencpp线程池中运行
concurrencpp::result<void> process_register_event_async(coroutine_data_t *data, 
                                   nua_event_t event, 
                                   int status, 
                                   char const *phrase, 
                                   nua_t *nua, 
                                   nua_handle_t *nh, 
                                   sip_t const *sip, 
                                   tagi_t tags[]) {
    if (!sip || !sip->sip_request || 
        sip->sip_request->rq_method != sip_method_register) {
        co_return;
    }
    
    printf("\n=== concurrencpp协程处理注册请求 ===\n");
    printf("用户: %s\n", sip->sip_from->a_url->url_user);
    
    // 从Contact头获取联系信息
    char contact_uri[256];
    if (sip->sip_contact) {
        sip_url_e(sip->sip_contact->m_url, contact_uri, sizeof(contact_uri));
        printf("联系地址: %s\n", contact_uri);
    }
    
    // 获取Expires头
    int expires = 3600; // 默认1小时
    if (sip->sip_expires) {
        expires = sip->sip_expires->ex_delta;
    }
    
    // 处理注册请求
    std::string user = sip->sip_from->a_url->url_user;
    std::string call_id = sip->sip_call_id->i_id;
    
    if (expires > 0) {
        // 注册用户
        data->user_manager->registerUser(user, contact_uri, call_id, expires);
    } else {
        // 注销用户
        data->user_manager->unregisterUser(user, call_id);
    }
    
    // 创建响应句柄并发送200 OK
    nua_handle_t *reg_nh = nua_handle(nua, nh, TAG_END());
    nua_respond(reg_nh, 200, phrase, 
        SIPTAG_CONTACT(sip->sip_contact),
        TAG_END());
    
    nua_handle_destroy(reg_nh);
    printf(">>> 已发送注册响应\n");
    co_return;
}

// 注册事件处理函数 - 提交到concurrencpp线程池
void process_register_event(coroutine_data_t *data, 
                           nua_event_t event, 
                           int status, 
                           char const *phrase, 
                           nua_t *nua, 
                           nua_handle_t *nh, 
                           sip_t const *sip, 
                           tagi_t tags[]) {
    // 创建异步处理数据结构体
    async_register_data_t *async_data = (async_register_data_t *)malloc(sizeof(async_register_data_t));
    if (!async_data) {
        printf("错误: 分配异步数据内存失败\n");
        return;
    }
    
    // 复制基本数据
    async_data->data = data;
    async_data->event = event;
    async_data->status = status;
    async_data->nua = nua;
    
    // 复制phrase
    if (phrase) {
        async_data->phrase = strdup(phrase);
    } else {
        async_data->phrase = NULL;
    }
    
    // 增加nua_handle引用计数
    async_data->nh = nua_handle_ref(nh);
    
    // 复制SIP消息
    if (sip) {
        async_data->sip = sip_dup(data->root, sip);
    } else {
        async_data->sip = NULL;
    }
    
    // 使用轮询方式分配注册事件到不同线程执行器
    size_t thread_index = get_next_register_thread_index();
    auto thread_pool = g_thread_pools[thread_index];
    
    // 提交异步任务到选定的线程执行器
    thread_pool->submit([async_data]() -> concurrencpp::result<void> {
        // 调用异步处理函数
        co_await process_register_event_async(
            async_data->data, 
            async_data->event, 
            async_data->status, 
            async_data->phrase, 
            async_data->nua, 
            async_data->nh, 
            async_data->sip, 
            NULL);  // 简化处理，忽略tags
        
        // 释放资源
        if (async_data->phrase) {
            free(async_data->phrase);
        }
        if (async_data->nh) {
            nua_handle_destroy(async_data->nh);
        }
        if (async_data->sip) {
            sip_free(async_data->sip);
        }
        free(async_data);
        
        co_return;
    });
}

// 从SDP中提取RTP信息
bool extract_rtp_info(const char *sdp, struct sockaddr_in *rtp_addr) {
    if (!sdp || !rtp_addr) return false;
    
    char *sdp_copy = strdup(sdp);
    if (!sdp_copy) return false;
    
    char *line = strtok(sdp_copy, "\r\n");
    bool found_ip = false;
    bool found_port = false;
    
    while (line) {
        if (strncmp(line, "c=IN IP4 ", 9) == 0) {
            char ip[32];
            sscanf(line + 9, "%31s", ip);
            rtp_addr->sin_addr.s_addr = inet_addr(ip);
            found_ip = true;
        }
        else if (strncmp(line, "m=audio ", 8) == 0) {
            int port;
            sscanf(line + 8, "%d", &port);
            rtp_addr->sin_port = htons(port);
            rtp_addr->sin_family = AF_INET;
            found_port = true;
        }
        line = strtok(NULL, "\r\n");
    }
    
    free(sdp_copy);
    return found_ip && found_port;
}

// 呼叫事件协程处理函数 - 在concurrencpp线程池中运行
concurrencpp::result<void> process_call_event_async(coroutine_data_t *data, 
                              nua_event_t event, 
                              int status, 
                              char const *phrase, 
                              nua_t *nua, 
                              nua_handle_t *nh, 
                              sip_t const *sip, 
                              tagi_t tags[]) {
    switch (event) {
    case nua_r_invite:
        /* 收到呼叫邀请 */
        printf("\n=== concurrencpp协程处理呼叫邀请 ===\n");
        printf("主叫: %s\n", sip->sip_from->a_url->url_user);
        printf("被叫: %s\n", sip->sip_to->a_url->url_user);
        printf("Call-ID: %s\n", sip->sip_call_id->i_id);
        
        // 检查被叫用户是否注册
        std::string to_user = sip->sip_to->a_url->url_user;
        auto reg = data->user_manager->getUserRegistration(to_user);
        
        if (!reg) {
            printf("错误: 被叫用户 %s 未注册\n", to_user.c_str());
            nua_respond(nh, 404, "Not Found", TAG_END());
            co_return;
        }
        
        // 从SDP中提取主叫RTP信息
        struct sockaddr_in caller_rtp_addr;
        if (sip->sip_payload) {
            extract_rtp_info(sip->sip_payload->pl_data, &caller_rtp_addr);
            printf("主叫RTP地址: %s:%d\n", 
                   inet_ntoa(caller_rtp_addr.sin_addr),
                   ntohs(caller_rtp_addr.sin_port));
        }
        
        // 创建呼叫会话
        std::string call_id = sip->sip_call_id->i_id;
        std::string from_user = sip->sip_from->a_url->url_user;
        CallSession *session = data->call_manager->createCallSession(
            call_id, from_user, to_user, nh);
        
        if (!session) {
            printf("错误: 创建呼叫会话失败\n");
            nua_respond(nh, 500, "Server Internal Error", TAG_END());
            co_return;
        }
        
        // 保存主叫RTP地址
        session->caller_rtp = caller_rtp_addr;
        
        // 发送180振铃
        nua_respond(nh, 180, "Ringing", TAG_END());
        
        // 发起B2B呼叫到被叫用户
        data->call_manager->makeOutgoingCall(nua, session, reg->contact_uri);
        
        break;
        
    case nua_i_media_update:
        // 媒体更新事件，处理RTP转发
        break;
        
    case nua_r_bye:
        // 处理挂断请求
        if (sip->sip_call_id) {
            std::string call_id = sip->sip_call_id->i_id;
            CallSession *session = data->call_manager->getCallSession(call_id);
            
            if (session) {
                printf("\n=== concurrencpp协程处理挂断请求 ===\n");
                printf("Call-ID: %s\n", call_id.c_str());
                
                // 发送200 OK响应
                nua_respond(nh, 200, "OK", TAG_END());
                
                // 向另一方发送BYE
                if (nh == session->incoming_nh && session->outgoing_nh) {
                    nua_bye(session->outgoing_nh, TAG_END());
                } else if (nh == session->outgoing_nh && session->incoming_nh) {
                    nua_bye(session->incoming_nh, TAG_END());
                }
                
                // 移除呼叫会话
                data->call_manager->removeCallSession(call_id);
            }
        }
        break;
        
    default:
        // 其他呼叫相关事件
        printf("concurrencpp协程处理呼叫事件: %s (状态=%d)\n", 
               nua_event_name(event), status);
        break;
    }
    co_return;
}

// 呼叫事件处理函数 - 提交到concurrencpp线程池
void process_call_event(coroutine_data_t *data, 
                               nua_event_t event, 
                               int status, 
                               char const *phrase, 
                               nua_t *nua, 
                               nua_handle_t *nh, 
                               sip_t const *sip, 
                               tagi_t tags[]) {
    // 创建异步处理数据结构体
    async_call_data_t *async_data = (async_call_data_t *)malloc(sizeof(async_call_data_t));
    if (!async_data) {
        printf("错误: 分配异步数据内存失败\n");
        return;
    }
    
    // 复制基本数据
    async_data->data = data;
    async_data->event = event;
    async_data->status = status;
    async_data->nua = nua;
    
    // 复制phrase
    if (phrase) {
        async_data->phrase = strdup(phrase);
    } else {
        async_data->phrase = NULL;
    }
    
    // 增加nua_handle引用计数
    async_data->nh = nua_handle_ref(nh);
    
    // 复制SIP消息
    if (sip) {
        async_data->sip = sip_dup(data->root, sip);
    } else {
        async_data->sip = NULL;
    }
    
    // 提取callid用于哈希分配线程
    std::string callid;
    if (sip && sip->sip_call_id && sip->sip_call_id->i_id) {
        callid = sip->sip_call_id->i_id;
    } else {
        // 如果没有callid，使用随机分配
        callid = std::to_string(rand());
    }
    
    // 根据callid哈希选择线程执行器
    size_t thread_index = hash_callid(callid);
    auto thread_pool = g_thread_pools[thread_index];
    
    // 提交异步任务到选定的线程执行器
    thread_pool->submit([async_data]() -> concurrencpp::result<void> {
        // 调用异步处理函数
        co_await process_call_event_async(
            async_data->data, 
            async_data->event, 
            async_data->status, 
            async_data->phrase, 
            async_data->nua, 
            async_data->nh, 
            async_data->sip, 
            NULL);  // 简化处理，忽略tags
        
        // 释放资源
        if (async_data->phrase) {
            free(async_data->phrase);
        }
        if (async_data->nh) {
            nua_handle_destroy(async_data->nh);
        }
        if (async_data->sip) {
            sip_free(async_data->sip);
        }
        free(async_data);
        
        co_return;
    });
}

// 主回调函数 - 处理所有nua事件
void nua_callback(nua_event_t event,
			       int status, char const *phrase,
			       nua_t *nua, nua_magic_t *magic,
			       nua_handle_t *nh, nua_hmagic_t *hmagic,
			       sip_t const *sip,
			       tagi_t tags[])
{
    server_t *s = (server_t*)magic;
    
    // 根据事件类型决定是否在协程中处理
    switch (event) {
    /*---------- 注册相关事件 ----------*/
    case nua_r_register: {
        /* 在协程中处理注册请求 */
        if (sip && sip->sip_request && 
            sip->sip_request->rq_method == sip_method_register) {
            
            // 向协程发送注册事件处理请求
            process_register_event(&s->coroutine_data, event, status, phrase, 
                                 nua, nh, sip, tags);
        }
        break;
    }
    
    /*---------- 呼叫相关事件 ----------*/
    case nua_r_invite:
    case nua_i_media_update:
    case nua_r_bye:
    case nua_r_cancel:
    case nua_r_ack:
        /* 在协程中处理呼叫相关事件 */
        process_call_event(&s->coroutine_data, event, status, phrase, 
                         nua, nh, sip, tags);
        break;
    
    /*---------- 其他事件 ----------*/
    case nua_i_state:
        printf("状态改变: %d %s\n", status, phrase);
        break;
        
    case nua_i_error:
        fprintf(stderr, "错误: %d %s\n", status, phrase);
        break;
        
    default:
        printf("收到未处理事件: %s (状态=%d)\n", 
               nua_event_name(event), status);
        break;
    }
}
