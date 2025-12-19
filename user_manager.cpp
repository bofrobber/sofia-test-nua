#include "user_manager.h"

UserManager::UserManager(su_home_t *h) : home(h) {}
    
// 注册用户
bool UserManager::registerUser(const std::string &user, const std::string &contact_uri, 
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
bool UserManager::unregisterUser(const std::string &user, const std::string &call_id) {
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
std::shared_ptr<UserRegistration> UserManager::getUserRegistration(const std::string &user) {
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
void UserManager::cleanupExpiredUsers() {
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
