#include "common.h"

// 全局变量定义
concurrencpp::runtime *g_runtime = nullptr;
std::vector<concurrencpp::thread_pool_executor *> g_thread_pools;
const int THREAD_POOL_COUNT = 16;

// 注册事件轮询计数器（原子操作）
std::atomic<size_t> register_event_counter(0);

// 全局实例
server_t *G = NULL;

// 日志函数
void my_logger(void *stream, char const *fmt, va_list ap) {
    fprintf(stderr, "[LOG] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
}

// URL转换为字符串
std::string url_as_string(sip_uri_t const* url) {
    if (!url) return "";
    char buf[1024];
    sip_url_e(url, buf, sizeof(buf));
    return std::string(buf);
}
