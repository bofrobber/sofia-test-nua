#include "common.h"
#include "user_manager.h"
#include "call_manager.h"
#include "sip_handler.h"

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
