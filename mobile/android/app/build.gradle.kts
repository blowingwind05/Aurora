plugins {
  alias(libs.plugins.android.application)
  alias(libs.plugins.compose.compiler)
  alias(libs.plugins.kotlin.serialization)
}

// Use the same C parser in host-side JVM tests and on the Android device.
val protocolBuild = layout.buildDirectory.dir("protocol-jvm")
val configureProtocolJvm by tasks.registering(Exec::class) {
  inputs.files("src/main/cpp/CMakeLists.txt", "../../../shared/CMakeLists.txt", "../../../shared/AuroraShared.cmake")
  outputs.file(protocolBuild.map { it.file("CMakeCache.txt") })
  commandLine("cmake", "-S", file("src/main/cpp"), "-B", protocolBuild.get().asFile,
      "-DCMAKE_BUILD_TYPE=Release", "-DJAVA_HOME=" + System.getProperty("java.home").replace('\\', '/'))
}
val buildProtocolJvm by tasks.registering(Exec::class) {
  dependsOn(configureProtocolJvm)
  inputs.files(fileTree("../../../shared/protocol"), fileTree("../../../shared/session"),
      fileTree("../../core/include"), "src/main/cpp/video_protocol_jni.cpp")
  outputs.file(protocolBuild.map { it.file(System.mapLibraryName("aurora_shared_jni")) })
  commandLine("cmake", "--build", protocolBuild.get().asFile, "--config", "Release", "--target", "aurora_shared_jni")
}
tasks.withType<org.gradle.api.tasks.testing.Test>().configureEach {
  dependsOn(buildProtocolJvm)
  systemProperty("java.library.path", protocolBuild.get().asFile.absolutePath)
}

android {
  namespace = "io.github.blowingwind05.aurora"
  compileSdk = 37
  compileSdkMinor = 0
  ndkVersion = "27.3.13750724"

  defaultConfig {
    applicationId = "io.github.blowingwind05.aurora"
    minSdk = 26
    targetSdk = 37
    manifestPlaceholders["auroraLabel"] = "@string/app_name"
    versionCode = 900
    versionName = "0.9.0"

    testInstrumentationRunner = if (providers.gradleProperty("auroraEgressTests").orNull == "true")
        "io.github.blowingwind05.aurora.NetworkEgressRunner" else "androidx.test.runner.AndroidJUnitRunner"

    ndk {
      abiFilters += listOf("arm64-v8a", "x86_64")
    }

    externalNativeBuild {
      cmake {
        cppFlags += "-std=c++17"
        arguments += listOf("-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON")
      }
    }
  }

  externalNativeBuild {
    cmake {
      path = file("src/main/cpp/CMakeLists.txt")
      version = "3.31.6"
    }
  }

  // CI may restore the same test identity as a local build without changing release signing.
  providers.environmentVariable("AURORA_ANDROID_DEBUG_STORE").orNull?.let { path ->
    signingConfigs.getByName("debug").storeFile = file(path).also {
      require(it.isFile) { "Missing Aurora debug keystore" }
    }
  }

  buildTypes {
    debug {
      val trace = providers.gradleProperty("auroraDiagnostics").orNull == "true"
      buildConfigField("boolean", "DIAGNOSTICS", trace.toString())
      if (trace) {
        versionNameSuffix = "-diagnostic.6"
        manifestPlaceholders["auroraLabel"] = "Aurora 诊断版"
      }
    }
    release {
      buildConfigField("boolean", "DIAGNOSTICS", "false")
      isMinifyEnabled = false
      proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
    }
  }

  compileOptions {
    sourceCompatibility = JavaVersion.VERSION_17
    targetCompatibility = JavaVersion.VERSION_17
  }

  buildFeatures {
    compose = true
    aidl = false
    buildConfig = true
    shaders = false
  }

  packaging {
    jniLibs {
      useLegacyPackaging = false
    }
    resources {
      excludes += "/META-INF/{AL2.0,LGPL2.1}"
    }
  }
}

kotlin {
  jvmToolchain(17)
}

dependencies {
  val composeBom = platform(libs.androidx.compose.bom)
  implementation(composeBom)
  androidTestImplementation(composeBom)

  implementation(libs.androidx.core.ktx)
  implementation(libs.androidx.lifecycle.runtime.ktx)
  implementation(libs.androidx.lifecycle.runtime.compose)
  implementation(libs.androidx.lifecycle.viewmodel.compose)
  implementation(libs.androidx.activity.compose)

  implementation(libs.androidx.compose.foundation)
  implementation(libs.androidx.compose.ui)
  implementation(libs.androidx.compose.ui.tooling.preview)
  implementation(libs.androidx.compose.material3)

  implementation(libs.kotlinx.coroutines.android)
  implementation(libs.kotlinx.serialization.json)
  implementation("com.squareup.okhttp3:okhttp:4.12.0")
  val zstd = "com.github.luben:zstd-jni:1.5.7-4"
  implementation("$zstd@aar")
  testRuntimeOnly("$zstd@jar") // Host JNI binaries for JVM patch tests.

  implementation(libs.androidx.navigation3.ui)
  implementation(libs.androidx.navigation3.runtime)
  implementation(libs.androidx.lifecycle.viewmodel.navigation3)

  debugImplementation(libs.androidx.compose.ui.tooling)
  debugImplementation(libs.androidx.compose.ui.test.manifest)

  testImplementation(libs.junit)
  testImplementation(libs.kotlinx.coroutines.test)

  androidTestImplementation(libs.androidx.compose.ui.test.junit4)
  androidTestImplementation(libs.androidx.test.core)
  androidTestImplementation(libs.androidx.test.ext.junit)
  androidTestImplementation(libs.androidx.test.runner)
  androidTestImplementation(libs.androidx.test.espresso.core)
}
