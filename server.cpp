/**
 * 基于nua的SIP服务端示例
 * 功能：1. 接收SIP注册  2. B2B呼叫处理  3. RTP转发  4. 协程处理
 * 编译：make
 * 运行：./simple_nuas
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <map>
#include <string>
#include <sofia-sip/su_wait.h>
#include <sofia-sip/su_log.h>
#include <sofia-sip/su_alloc.h>
#include <sofia-sip/nta.h>
#include <sofia-sip/sip.h>
#include <sofia-sip/nua.h>
#include <sofia-sip/soa.h>
#include <sofia-sip/su_tag_io.h>

// 添加concurrencpp库头文件
#include "E:\code\meeting\base_module\msg_bus\dpd\inc\concurrencpp\concurrencpp.h"

// 全局concurrencpp运行时指针
static concurrencpp::runtime *g_runtime = nullptr;
// 多线程池执行器，用于实现callid的线程亲和性
static std::vector<concurrencpp::thread_pool_executor *> g_thread_pools;
static const int THREAD_POOL_COUNT = 16;  // 线程池数量，与线程数一致

// 注册事件轮询计数器（原子操作）
static std::atomic<size_t> register_event_counter(0);

// CallID哈希函数，将相同callid的请求分配到同一个线程执行器
inline size_t hash_callid(const std::string &callid) {
    std::hash<std::string> hasher;
    return hasher(callid) % THREAD_POOL_COUNT;
}

// 注册事件轮询分配函数
inline size_t get_next_register_thread_index() {
    return register_event_counter++ % THREAD_POOL_COUNT;
}


// 协程相关宏定义
#define COROUTINE_STACK_SIZE (1024 * 1024)  // 1MB栈大小

// 用户注册信息
struct UserRegistration {
    std::string user;           // 用户名
    std::string contact_uri;    // 联系URI
    std::string call_id;        // Call-ID
    time_t expires;             // 过期时间
};

// 呼叫会话信息
struct CallSession {
    std::string call_id;        // Call-ID
    std::string from_user;      // 主叫用户
    std::string to_user;        // 被叫用户
    nua_handle_t *incoming_nh;  // 入呼叫句柄
    nua_handle_t *outgoing_nh;  // 出呼叫句柄
    bool established;           // 呼叫是否建立
    
    // RTP转发信息
    struct sockaddr_in caller_rtp;   // 主叫RTP地址
    struct sockaddr_in callee_rtp;   // 被叫RTP地址
    su_socket_t rtp_socket;          // RTP转发套接字
};

// 用户管理类
class UserManager {
private:
    std::map<std::string, std::shared_ptr<UserRegistration>> users;  // 用户注册信息表（智能指针管理）
    su_home_t *home;  // 内存分配器
    std::mutex users_mutex;  // 用户表互斥锁
    
public:
    UserManager(su_home_t *h) : home(h) {}
    
    // 注册用户
    bool registerUser(const std::string &user, const std::string &contact_uri, 
                      const std::string &call_id, int expires) {
        std::lock_guard<std::mutex> lock(users_mutex);
        
        auto reg = std::make_shared<UserRegistration>();
        reg->user = user;
        reg->contact_uri = contact_uri;
        reg->call_id = call_id;
        reg->expires = time(NULL) + expires;
        
        users[user] = reg;
        printf("User %s registered with contact %s, expires in %d seconds\n", 
               user.c_str(), contact_uri.c_str(), expires);
        return true;
    }
    
    // 注销用户
    bool unregisterUser(const std::string &user, const std::string &call_id) {
        std::lock_guard<std::mutex> lock(users_mutex);
        
        auto it = users.find(user);
        if (it != users.end() && it->second->call_id == call_id) {
            users.erase(it);
            printf("User %s unregistered\n", user.c_str());
            return true;
        }
        return false;
    }
    
    // 获取用户注册信息
    std::shared_ptr<UserRegistration> getUserRegistration(const std::string &user) {
        std::lock_guard<std::mutex> lock(users_mutex);
        
        auto it = users.find(user);
        if (it != users.end()) {
            // 检查是否过期
            if (time(NULL) < it->second->expires) {
                return it->second;
            } else {
                // 已过期，移除
                users.erase(it);
            }
        }
        return nullptr;
    }
    
    // 清理过期用户
    void cleanupExpiredUsers() {
        std::lock_guard<std::mutex> lock(users_mutex);
        
        time_t now = time(NULL);
        for (auto it = users.begin(); it != users.end();) {
            if (it->second->expires <= now) {
                printf("User %s registration expired\n", it->second->user.c_str());
                it = users.erase(it);
            } else {
                ++it;
            }
        }
    }
};

// B2B呼叫管理类
class B2BCallManager {
private:
    // 分表结构：每个线程对应一个呼叫表
    struct CallTable {
        std::map<std::string, CallSession> calls;  // 呼叫会话表
    };
    
    CallTable call_tables[THREAD_POOL_COUNT];  // 分表数组，与线程数一致
    su_home_t *home;  // 内存分配器
    UserManager *user_manager;  // 用户管理器
    
    // 根据callid获取对应的表
    CallTable &getCallTable(const std::string &call_id) {
        size_t index = hash_callid(call_id);
        return call_tables[index];
    }
    
public:
    B2BCallManager(su_home_t *h, UserManager *um) : home(h), user_manager(um) {}
    
    // 创建新的呼叫会话
    CallSession *createCallSession(const std::string &call_id, 
                                  const std::string &from_user, 
                                  const std::string &to_user, 
                                  nua_handle_t *incoming_nh) {
        CallTable &table = getCallTable(call_id);
        
        CallSession session;
        session.call_id = call_id;
        session.from_user = from_user;
        session.to_user = to_user;
        session.incoming_nh = incoming_nh;
        session.outgoing_nh = NULL;
        session.established = false;
        session.rtp_socket = -1;
        
        table.calls[call_id] = session;
        printf("Created call session %s from %s to %s\n", 
               call_id.c_str(), from_user.c_str(), to_user.c_str());
        return &table.calls[call_id];
    }
    
    // 获取呼叫会话
    CallSession *getCallSession(const std::string &call_id) {
        CallTable &table = getCallTable(call_id);
        
        auto it = table.calls.find(call_id);
        if (it != table.calls.end()) {
            return &it->second;
        }
        return NULL;
    }
    
    // 移除呼叫会话
    void removeCallSession(const std::string &call_id) {
        CallTable &table = getCallTable(call_id);
        
        auto it = table.calls.find(call_id);
        if (it != table.calls.end()) {
            // 清理资源
            if (it->second.rtp_socket > 0) {
                close(it->second.rtp_socket);
            }
            table.calls.erase(it);
            printf("Removed call session %s\n", call_id.c_str());
        }
    }
    
    // 发起B2B呼叫
    nua_handle_t *makeOutgoingCall(nua_t *nua, CallSession *session, 
                                 const std::string &to_uri) {
        if (!session) return NULL;
        
        // 创建出呼叫句柄
        session->outgoing_nh = nua_handle(nua, NULL, 
            SIPTAG_TO_STR(to_uri.c_str()),
            SIPTAG_FROM_STR("sip:b2b@127.0.0.1"),
            TAG_END());
        
        // 发起INVITE请求
        nua_invite(session->outgoing_nh, 
            SOATAG_USER_SDP_STR(""),
            TAG_END());
        
        return session->outgoing_nh;
    }
    
    // 设置RTP地址
    void setCallerRtpAddr(CallSession *session, const struct sockaddr_in &addr) {
        if (session) {
            session->caller_rtp = addr;
        }
    }
    
    void setCalleeRtpAddr(CallSession *session, const struct sockaddr_in &addr) {
        if (session) {
            session->callee_rtp = addr;
        }
    }
    
    // 初始化RTP转发
    bool initRtpForwarding(CallSession *session) {
        if (!session) return false;
        
        // 创建RTP转发套接字
        session->rtp_socket = socket(AF_INET, SOCK_DGRAM, 0);
        if (session->rtp_socket < 0) {
            perror("Failed to create RTP socket");
            return false;
        }
        
        // 绑定到任意端口
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(0);
        
        if (bind(session->rtp_socket, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            perror("Failed to bind RTP socket");
            close(session->rtp_socket);
            session->rtp_socket = -1;
            return false;
        }
        
        printf("Initialized RTP forwarding for call %s\n", session->call_id.c_str());
        return true;
    }
    
    // 转发RTP包
    void forwardRtpPacket(CallSession *session, const unsigned char *packet, size_t len, 
                         bool from_caller) {
        if (!session || session->rtp_socket < 0) return;
        
        struct sockaddr_in *dest = from_caller ? &session->callee_rtp : &session->caller_rtp;
        sendto(session->rtp_socket, packet, len, 0, 
               (struct sockaddr*)dest, sizeof(*dest));
    }
};

// 协程数据结构
typedef struct coroutine_data {
    su_root_t *root;
    nua_t *nua;
    UserManager *user_manager;
    B2BCallManager *call_manager;
} coroutine_data_t;

/*========== 配置区 ==========*/
#define LISTEN_ADDR    "127.0.0.1"      /* 监听地址 */
#define SIP_PORT       "5060"           /* SIP端口 */
#define RTP_PORT       "10000"          /* 起始RTP端口（偶数）*/
#define PCM_FILE       "welcome.pcm"    /* 语音文件（8kHz PCMU）*/
#define PCM_SAMPLE_RATE 8000            /* 采样率 */
#define PCM_PACKET_MS   20              /* 每个RTP包20ms音频 */
/*============================*/

/* 全局上下文结构 */
typedef struct server_context {
    su_root_t    *root;          /* 事件循环根 */
    nua_t        *nua;           /* nua实例 */
    nua_handle_t *reg_handle;    /* 用于服务器自身的注册句柄（可选）*/
    int          running;        /* 运行标志 */
    
    /* 业务逻辑组件 */
    UserManager  *user_manager;  /* 用户管理器 */
    B2BCallManager *call_manager;/* B2B呼叫管理器 */
    su_home_t    *home;          /* 内存分配器 */
    
    /* 协程数据 - 用于传递给concurrencpp协程 */
    coroutine_data_t coroutine_data; /* 协程数据 */
} server_t;

/* 全局实例 */
static server_t *G = NULL;

/* 日志函数 */
void my_logger(void *stream, char const *fmt, va_list ap) {
    fprintf(stderr, "[LOG] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
}

/*========== 协程相关函数 ==========*/
/* 注意：已使用concurrencpp库替代原来的sofia-sip协程实现 */

/* 异步处理所需的注册事件数据结构体 */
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

/* 异步处理所需的呼叫事件数据结构体 */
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

/* 注册事件协程处理函数 - 在concurrencpp线程池中运行 */
static concurrencpp::result<void> process_register_event_async(coroutine_data_t *data, 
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

/* 注册事件处理函数 - 提交到concurrencpp线程池 */
static void process_register_event(coroutine_data_t *data, 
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

/* 从SDP中提取RTP信息 */
static bool extract_rtp_info(const char *sdp, struct sockaddr_in *rtp_addr) {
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

/* 呼叫事件协程处理函数 - 在concurrencpp线程池中运行 */
static concurrencpp::result<void> process_call_event_async(coroutine_data_t *data, 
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

/* 呼叫事件处理函数 - 提交到concurrencpp线程池 */
static void process_call_event(coroutine_data_t *data, 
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

/*========== NUA回调函数（核心）==========*/

/* 主回调函数 - 处理所有nua事件 */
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

/*========== 主函数 ==========*/

/* 信号处理 */
std::string url_as_string(sip_uri_t const* url) {
    if (!url) return "";
    char buf[1024];
    sip_url_e(url, buf, sizeof(buf));
    return std::string(buf);
}

/* 信号处理 */
static void signal_handler(int signum) {
    printf("\n收到信号 %d，正在关闭服务器...\n", signum);
    if (G) {
        G->running = 0;
        su_root_break(G->root);
    }
}

int main(int argc, char *argv[]) {
    su_init();
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    /* 初始化concurrencpp运行时和线程池 */
    // 创建runtime，设置线程池大小为16（可根据系统资源调整）
    concurrencpp::runtime_options options;
    options.max_thread_pool_threads = THREAD_POOL_COUNT;  // 设置线程池大小
    g_runtime = new concurrencpp::runtime(options);
    
    // 修改main函数中的线程池创建代码
    // 创建多个单线程执行器，用于实现callid的线程亲和性
    g_thread_pools.reserve(THREAD_POOL_COUNT);
    for (int i = 0; i < THREAD_POOL_COUNT; i++) {
        concurrencpp::thread_pool_executor_options options;
        options.max_thread_count = 1;  // 每个池子1个线程，实现线程隔离
        options.thread_name = "sip-worker-" + std::to_string(i);
        g_thread_pools.emplace_back(std::make_shared<concurrencpp::thread_pool_executor>(options));
    }
    
    /* 创建服务器上下文 */
    server_t server = {0};
    G = &server;
    server.running = 1;
    srand(time(NULL));  /* 初始化随机数用于SSRC */
    
    /* 创建事件循环 */
    server.root = su_root_create(NULL);
    if (!server.root) {
        fprintf(stderr, "创建事件循环失败\n");
        return 1;
    }
    
    /* 初始化内存分配器 */
    server.home = su_home_create(server.root);
    if (!server.home) {
        fprintf(stderr, "创建内存分配器失败\n");
        su_root_destroy(server.root);
        return 1;
    }
    
    /* 初始化业务逻辑组件 */
    server.user_manager = new UserManager(server.home);
    server.call_manager = new B2BCallManager(server.home, server.user_manager);
    
    /* 创建nua实例（作为UAS服务器）*/
    server.nua = nua_create(server.root,
                           nua_callback,     /* 回调函数 */
                           &server,         /* magic指针 */
                           /* 关键配置标签 */
                           NUTAG_URL("sip:1000@127.0.0.1:5060"),
                           NUTAG_APPL_METHOD("REGISTER,INVITE,BYE"),
                           SOATAG_USER_SDP_STR(""),
                           TAG_END());
    
    if (!server.nua) {
        fprintf(stderr, "创建NUA实例失败\n");
        delete server.call_manager;
        delete server.user_manager;
        su_home_destroy(server.home);
        su_root_destroy(server.root);
        return 1;
    }
    
    /* 初始化协程数据 */
    server.coroutine_data.root = server.root;
    server.coroutine_data.nua = server.nua;
    server.coroutine_data.user_manager = server.user_manager;
    server.coroutine_data.call_manager = server.call_manager;
    
    /* 可选：为服务器自身创建注册句柄（如果需要向注册服务器注册）*/
    server.reg_handle = nua_handle(server.nua, NULL,
                                   SIPTAG_TO_STR("sip:1000@127.0.0.1"),
                                   TAG_END());
    
    printf("=================================\n");
    printf("  Simple NUA SIP Server 已启动\n");
    printf("=================================\n");
    printf("监听地址: sip:1000@%s:%s\n", LISTEN_ADDR, SIP_PORT);
    printf("RTP端口: %s\n", RTP_PORT);
    printf("语音文件: %s\n", PCM_FILE);
    printf("=================================\n");
    printf("等待事件...\n");
    printf("  1. 客户端可以向 sip:1000@127.0.0.1 注册\n");
    printf("  2. 客户端可以呼叫 sip:1000@127.0.0.1\n");
    printf("  3. 服务器将自动接听并播放欢迎语音\n");
    printf("按 Ctrl+C 退出\n");
    printf("=================================\n");
    
    /* 运行事件循环 */
    su_root_run(server.root);
    
    /*========== 清理资源 ==========*/
    printf("正在清理资源...\n");
    
    if (server.reg_handle)
        nua_handle_destroy(server.reg_handle);
    
    if (server.nua)
        nua_destroy(server.nua);
    
    /* 清理业务逻辑组件 */
    if (server.call_manager) {
        delete server.call_manager;
        server.call_manager = NULL;
    }
    if (server.user_manager) {
        delete server.user_manager;
        server.user_manager = NULL;
    }
    
    /* 清理内存分配器 */
    if (server.home) {
        su_home_destroy(server.home);
        server.home = NULL;
    }
    
    if (server.root)
        su_root_destroy(server.root);
    
    /* 清理concurrencpp运行时 */
    if (g_runtime) {
        delete g_runtime;
        g_runtime = nullptr;
        g_thread_pool = nullptr;
    }
    
    su_deinit();
    printf("服务器已关闭\n");
    
    return 0;
}