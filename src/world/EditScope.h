#pragma once

class FlagScope {
public:
    explicit FlagScope(bool& flag):m_flag(flag),m_previous(flag) {m_flag=true;}
    ~FlagScope() {m_flag=m_previous;}
    FlagScope(const FlagScope&)=delete;
    FlagScope& operator=(const FlagScope&)=delete;
private:
    bool& m_flag;
    bool m_previous;
};
