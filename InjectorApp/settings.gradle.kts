pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.PREFER_SETTINGS)
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "DFModInjector"
include(":app")

// VA 虚拟引擎源码由 CI 在构建前 clone 到 InjectorApp/va（本地构建同样适用）。
// 存在才挂上，不存在也能单独构建 app（此时免重装模式不可用，重打包模式照常）。
if (file("va/lib").exists()) {
    include(":va")
    project(":va").projectDir = file("va/lib")
}
