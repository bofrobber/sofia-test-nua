#ifndef USER_MANAGER_H
#define USER_MANAGER_H

#include "common.h"

// 用户管理类
class UserManager {
private:
    std::map<std::string, std::shared_ptr<UserRegistration>> users;  // 用户注册信息表（智能指针管理）
    su_home_t *home;  // 内存分配器
    std::mutex users_mutex;  // 用户表互斥锁
    
public:
    UserManager(su_home_t *h);
    
    // 注册用户
    bool registerUser(const std::string &user, const std::string &contact_uri, 
                      const std::string &call_id, int expires);
    
    // 注销用户
    bool unregisterUser(const std::string &user, const std::string &call_id);
    
    // 获取用户注册信息
    std::shared_ptr<UserRegistration> getUserRegistration(const std::string &user);
    
    // 清理过期用户
    void cleanupExpiredUsers();
};

#endif // USER_MANAGER_H
