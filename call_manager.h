#ifndef CALL_MANAGER_H
#define CALL_MANAGER_H

#include "common.h"
#include "user_manager.h"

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
    CallTable &getCallTable(const std::string &call_id);
    
public:
    B2BCallManager(su_home_t *h, UserManager *um);
    
    // 创建新的呼叫会话
    CallSession *createCallSession(const std::string &call_id, 
                                  const std::string &from_user, 
                                  const std::string &to_user, 
                                  nua_handle_t *incoming_nh);
    
    // 获取呼叫会话
    CallSession *getCallSession(const std::string &call_id);
    
    // 移除呼叫会话
    void removeCallSession(const std::string &call_id);
    
    // 发起B2B呼叫
    nua_handle_t *makeOutgoingCall(nua_t *nua, CallSession *session, 
                                 const std::string &to_uri);
    
    // 设置RTP地址
    void setCallerRtpAddr(CallSession *session, const struct sockaddr_in &addr);
    void setCalleeRtpAddr(CallSession *session, const struct sockaddr_in &addr);
    
    // 初始化RTP转发
    bool initRtpForwarding(CallSession *session);
    
    // 转发RTP包
    void forwardRtpPacket(CallSession *session, const unsigned char *packet, size_t len, 
                         bool from_caller);
};

#endif // CALL_MANAGER_H
