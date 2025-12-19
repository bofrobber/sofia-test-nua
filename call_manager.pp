#include "call_manager.h"

B2BCallManager::B2BCallManager(su_home_t *h, UserManager *um) : home(h), user_manager(um) {}

// 根据callid获取对应的表
B2BCallManager::CallTable &B2BCallManager::getCallTable(const std::string &call_id) {
    size_t index = hash_callid(call_id);
    return call_tables[index];
}
    
// 创建新的呼叫会话
CallSession *B2BCallManager::createCallSession(const std::string &call_id, 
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
CallSession *B2BCallManager::getCallSession(const std::string &call_id) {
    CallTable &table = getCallTable(call_id);
    
    auto it = table.calls.find(call_id);
    if (it != table.calls.end()) {
        return &it->second;
    }
    return NULL;
}

// 移除呼叫会话
void B2BCallManager::removeCallSession(const std::string &call_id) {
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
nua_handle_t *B2BCallManager::makeOutgoingCall(nua_t *nua, CallSession *session, 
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
void B2BCallManager::setCallerRtpAddr(CallSession *session, const struct sockaddr_in &addr) {
    if (session) {
        session->caller_rtp = addr;
    }
}

void B2BCallManager::setCalleeRtpAddr(CallSession *session, const struct sockaddr_in &addr) {
    if (session) {
        session->callee_rtp = addr;
    }
}
    
// 初始化RTP转发
bool B2BCallManager::initRtpForwarding(CallSession *session) {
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
void B2BCallManager::forwardRtpPacket(CallSession *session, const unsigned char *packet, size_t len, 
                         bool from_caller) {
    if (!session || session->rtp_socket < 0) return;
    
    struct sockaddr_in *dest = from_caller ? &session->callee_rtp : &session->caller_rtp;
    sendto(session->rtp_socket, packet, len, 0, 
           (struct sockaddr*)dest, sizeof(*dest));
}
