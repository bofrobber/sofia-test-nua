#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <map>
#include <string>
#include <atomic>
#include <mutex>
#include <vector>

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
extern concurrencpp::runtime *g_runtime;
// 多线程池执行器，用于实现callid的线程亲和性
extern std::vector<concurrencpp::thread_pool_executor *> g_thread_pools;
extern const int THREAD_POOL_COUNT;  // 线程池数量，与线程数一致

// 注册事件轮询计数器（原子操作）
extern std::atomic<size_t> register_event_counter;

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

// 配置区
#define LISTEN_ADDR    "127.0.0.1"      /* 监听地址 */
#define SIP_PORT       "5060"           /* SIP端口 */
#define RTP_PORT       "10000"          /* 起始RTP端口（偶数）*/
#define PCM_FILE       "welcome.pcm"    /* 语音文件（8kHz PCMU）*/
#define PCM_SAMPLE_RATE 8000            /* 采样率 */
#define PCM_PACKET_MS   20              /* 每个RTP包20ms音频 */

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

// 协程数据结构
typedef struct coroutine_data {
    su_root_t *root;
    nua_t *nua;
    class UserManager *user_manager;
    class B2BCallManager *call_manager;
} coroutine_data_t;

// 全局上下文结构
typedef struct server_context {
    su_root_t    *root;          /* 事件循环根 */
    nua_t        *nua;           /* nua实例 */
    nua_handle_t *reg_handle;    /* 用于服务器自身的注册句柄（可选）*/
    int          running;        /* 运行标志 */
    
    /* 业务逻辑组件 */
    class UserManager  *user_manager;  /* 用户管理器 */
    class B2BCallManager *call_manager;/* B2B呼叫管理器 */
    su_home_t    *home;          /* 内存分配器 */
    
    /* 协程数据 - 用于传递给concurrencpp协程 */
    coroutine_data_t coroutine_data; /* 协程数据 */
} server_t;

// 全局实例
extern server_t *G;

// 日志函数
void my_logger(void *stream, char const *fmt, va_list ap);

// URL转换为字符串
std::string url_as_string(sip_uri_t const* url);

#endif // COMMON_H
