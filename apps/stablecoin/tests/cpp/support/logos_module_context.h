#pragma once

struct LogosModules;

// What logos-module-builder gives a module: the modules it may call.
class LogosModuleContext {
public:
    virtual ~LogosModuleContext() = default;
    virtual void onContextReady() {}
    void setModules(LogosModules* modules) { m_modules = modules; }

protected:
    LogosModules& modules() const { return *m_modules; }

private:
    LogosModules* m_modules = nullptr;
};
