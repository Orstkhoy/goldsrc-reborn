package com.goldsrcreborn.app.data

import android.content.Context

class PreferencesRepository(context: Context) {
    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    fun loadGameOptions(): GameOptions = GameOptions(
        fov = prefs.getInt("default_fov", 90).coerceIn(60, 120),
        viewmodelFov = prefs.getInt("vm_fov", 74).coerceIn(54, 95),
        sensitivity = prefs.getFloat("sensitivity", 1.0f).coerceIn(0.2f, 4.0f),
        invertY = prefs.getBoolean("m_invert_y", false),
        textureFilter = prefs.getInt("r_texture_filter", 1).coerceIn(0, 1),
        anisotropy = prefs.getInt("r_anisotropy", 4).let { if (it in listOf(1, 2, 4, 8, 16)) it else 4 },
        hdTextures = prefs.getBoolean("r_hd_textures", true),
        detailTextures = prefs.getBoolean("r_detailtextures", true),
        overbright = prefs.getFloat("r_overbright", 1.85f).coerceIn(1.0f, 2.5f),
        gamma = prefs.getFloat("gamma", 2.2f).coerceIn(1.8f, 3.0f),
        brightness = prefs.getFloat("brightness", 0.0f).coerceIn(0.0f, 1.0f),
        dynamicLights = prefs.getBoolean("r_dynamic", true),
        rtMode = prefs.getInt("r_rt_mode", 0).coerceIn(0, 2),
        rtShadows = prefs.getBoolean("r_rt_shadows", true),
        rtReflections = prefs.getBoolean("r_rt_reflections", true),
        rtAo = prefs.getBoolean("r_rt_ao", true),
        rtGi = prefs.getBoolean("r_rt_gi", true),
        rtEmissive = prefs.getBoolean("r_rt_emissive", true),
        rtSvgfDenoiser = prefs.getBoolean("r_rt_svgf", true),
        rtUpscaleQuality = prefs.getString("r_upscaler_quality", "balanced").let {
            if (it in listOf("native", "quality", "balanced", "performance")) it!! else "balanced"
        },
        gravity = prefs.getInt("sv_gravity", 800).coerceIn(100, 1200),
        maxSpeed = prefs.getInt("sv_maxspeed", 320).coerceIn(150, 600),
        vsync = prefs.getBoolean("gl_vsync", false),
        fpsMax = prefs.getInt("fps_max", 0).coerceIn(0, 240),
        fullbright = prefs.getBoolean("r_fullbright", false),
        pvs = prefs.getBoolean("r_pvs", true),
        skybox = prefs.getBoolean("r_skybox", true),
        showPos = prefs.getBoolean("cl_showpos", false),
        showEngineFps = prefs.getBoolean("cl_showfps", false),
        netGraph = prefs.getInt("net_graph", 0).coerceIn(0, 3),
        volume = prefs.getFloat("volume", 0.80f).coerceIn(0.0f, 1.0f),
        mp3Volume = prefs.getFloat("mp3_volume", 0.80f).coerceIn(0.0f, 1.0f),
        roomDsp = prefs.getBoolean("room_dsp", true),
        mute = prefs.getBoolean("snd_mute", false),
        footsteps = prefs.getBoolean("snd_footsteps", true),
        hudDraw = prefs.getBoolean("hud_draw", true),
        hudScale = prefs.getFloat("hud_scale", 0.0f).coerceIn(0.0f, 3.0f),
        fastSwitch = prefs.getBoolean("hud_fastswitch", true),
        crosshair = prefs.getBoolean("crosshair", true),
        crosshairColor = prefs.getString("cl_crosshair_color", "green") ?: "green",
        crosshairSize = prefs.getString("cl_crosshair_size", "auto") ?: "auto",
        crosshairTranslucent = prefs.getBoolean("cl_crosshair_translucent", true),
        dynamicCrosshair = prefs.getBoolean("cl_dynamiccrosshair", true),
        drawViewmodel = prefs.getBoolean("r_drawviewmodel", true),
        rightHand = prefs.getBoolean("cl_righthand", true),
        autoBunnyHop = prefs.getBoolean("sv_autobunnyhopping", false),
        playerName = prefs.getString("player_name", "Freeman") ?: "Freeman"
    )

    fun saveGameOptions(options: GameOptions) {
        prefs.edit()
            .putInt("default_fov", options.fov)
            .putInt("vm_fov", options.viewmodelFov)
            .putFloat("sensitivity", options.sensitivity)
            .putBoolean("m_invert_y", options.invertY)
            .putInt("r_texture_filter", options.textureFilter)
            .putInt("r_anisotropy", options.anisotropy)
            .putBoolean("r_hd_textures", options.hdTextures)
            .putBoolean("r_detailtextures", options.detailTextures)
            .putFloat("r_overbright", options.overbright)
            .putFloat("gamma", options.gamma)
            .putFloat("brightness", options.brightness)
            .putBoolean("r_dynamic", options.dynamicLights)
            .putInt("r_rt_mode", options.rtMode)
            .putBoolean("r_rt_shadows", options.rtShadows)
            .putBoolean("r_rt_reflections", options.rtReflections)
            .putBoolean("r_rt_ao", options.rtAo)
            .putBoolean("r_rt_gi", options.rtGi)
            .putBoolean("r_rt_emissive", options.rtEmissive)
            .putBoolean("r_rt_svgf", options.rtSvgfDenoiser)
            .putString("r_upscaler_quality", options.rtUpscaleQuality)
            .putInt("sv_gravity", options.gravity)
            .putInt("sv_maxspeed", options.maxSpeed)
            .putBoolean("gl_vsync", options.vsync)
            .putInt("fps_max", options.fpsMax)
            .putBoolean("r_fullbright", options.fullbright)
            .putBoolean("r_pvs", options.pvs)
            .putBoolean("r_skybox", options.skybox)
            .putBoolean("cl_showpos", options.showPos)
            .putBoolean("cl_showfps", options.showEngineFps)
            .putInt("net_graph", options.netGraph)
            .putFloat("volume", options.volume)
            .putFloat("mp3_volume", options.mp3Volume)
            .putBoolean("room_dsp", options.roomDsp)
            .putBoolean("snd_mute", options.mute)
            .putBoolean("snd_footsteps", options.footsteps)
            .putBoolean("hud_draw", options.hudDraw)
            .putFloat("hud_scale", options.hudScale)
            .putBoolean("hud_fastswitch", options.fastSwitch)
            .putBoolean("crosshair", options.crosshair)
            .putString("cl_crosshair_color", options.crosshairColor)
            .putString("cl_crosshair_size", options.crosshairSize)
            .putBoolean("cl_crosshair_translucent", options.crosshairTranslucent)
            .putBoolean("cl_dynamiccrosshair", options.dynamicCrosshair)
            .putBoolean("r_drawviewmodel", options.drawViewmodel)
            .putBoolean("cl_righthand", options.rightHand)
            .putBoolean("sv_autobunnyhopping", options.autoBunnyHop)
            .putString("player_name", options.playerName)
            .apply()
    }

    fun loadBotConfig(): BotConfig = BotConfig(
        botQuota = prefs.getInt("bot_quota", 6).coerceIn(0, 32),
        botDifficulty = prefs.getInt("bot_difficulty", 1).coerceIn(0, 3),
        botDebug = prefs.getInt("bot_debug", 0).coerceIn(0, 3)
    )

    fun saveBotConfig(config: BotConfig) {
        prefs.edit()
            .putInt("bot_quota", config.botQuota.coerceIn(0, 32))
            .putInt("bot_difficulty", config.botDifficulty.coerceIn(0, 3))
            .putInt("bot_debug", config.botDebug.coerceIn(0, 3))
            .apply()
    }

    fun loadTouchLayoutConfig(): TouchLayoutConfig = TouchLayoutConfig(
        controlScale = prefs.getFloat("touch_scale", 1.0f).coerceIn(0.65f, 1.45f),
        controlOpacity = prefs.getFloat("touch_opacity", 0.80f).coerceIn(0.25f, 1.0f),
        stickDeadzone = prefs.getFloat("touch_deadzone", 0.10f).coerceIn(0.02f, 0.35f),
        lookSensitivity = prefs.getFloat("touch_look_sens", 1.0f).coerceIn(0.4f, 2.5f),
        gyroEnabled = prefs.getBoolean("touch_gyro", false),
        gyroSensitivity = prefs.getFloat("touch_gyro_sens", 1.0f).coerceIn(0.25f, 3.0f),
        autoSprint = prefs.getBoolean("touch_auto_sprint", true),
        crouchHoldMode = prefs.getBoolean("touch_crouch_hold", false),
        showWeaponStrip = prefs.getBoolean("touch_weapon_strip", true),
        leftHanded = prefs.getBoolean("touch_left_handed", false),
        showActionLabels = prefs.getBoolean("touch_show_labels", true)
    )

    fun saveTouchLayoutConfig(config: TouchLayoutConfig) {
        prefs.edit()
            .putFloat("touch_scale", config.controlScale)
            .putFloat("touch_opacity", config.controlOpacity)
            .putFloat("touch_deadzone", config.stickDeadzone)
            .putFloat("touch_look_sens", config.lookSensitivity)
            .putBoolean("touch_gyro", config.gyroEnabled)
            .putFloat("touch_gyro_sens", config.gyroSensitivity)
            .putBoolean("touch_auto_sprint", config.autoSprint)
            .putBoolean("touch_crouch_hold", config.crouchHoldMode)
            .putBoolean("touch_weapon_strip", config.showWeaponStrip)
            .putBoolean("touch_left_handed", config.leftHanded)
            .putBoolean("touch_show_labels", config.showActionLabels)
            .apply()
    }

    fun getSavedValveTreeUri(): String? = prefs.getString("saved_valve_tree_uri", null)

    fun setSavedValveTreeUri(uri: String?) {
        prefs.edit().apply {
            if (uri == null) remove("saved_valve_tree_uri") else putString("saved_valve_tree_uri", uri)
        }.apply()
    }

    fun getSelectedModSubdir(): String? = prefs.getString("saved_mod_subdir", null)

    fun setSelectedModSubdir(subdir: String?) {
        prefs.edit().apply {
            if (subdir == null) remove("saved_mod_subdir") else putString("saved_mod_subdir", subdir)
        }.apply()
    }

    fun isVoicePttEnabled(): Boolean = prefs.getBoolean("voice_ptt_enabled", true)

    fun setVoicePttEnabled(enabled: Boolean) {
        prefs.edit().putBoolean("voice_ptt_enabled", enabled).apply()
    }

    companion object {
        private const val PREFS_NAME = "goldsrc_reborn_options"
    }
}
