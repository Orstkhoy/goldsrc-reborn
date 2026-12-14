package com.goldsrcreborn.app.data

import android.content.Context

class PreferencesRepository(context: Context) {
    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    fun loadGameOptions(): GameOptions = GameOptions(
        fov = prefs.getInt("default_fov", 90).coerceIn(60, 120),
        sensitivity = prefs.getFloat("sensitivity", 1.0f).coerceIn(0.2f, 4.0f),
        invertY = prefs.getBoolean("m_invert_y", false),
        textureFilter = prefs.getInt("r_texture_filter", 1).coerceIn(0, 1),
        anisotropy = prefs.getInt("r_anisotropy", 1).let { if (it in listOf(1, 2, 4, 8, 16)) it else 1 },
        overbright = prefs.getFloat("r_overbright", 1.85f).coerceIn(1.0f, 2.5f),
        gravity = prefs.getInt("sv_gravity", 800).coerceIn(100, 1200),
        maxSpeed = prefs.getInt("sv_maxspeed", 320).coerceIn(150, 600),
        vsync = prefs.getBoolean("gl_vsync", false),
        fpsMax = prefs.getInt("fps_max", 0).coerceIn(0, 240),
        fullbright = prefs.getBoolean("r_fullbright", false),
        pvs = prefs.getBoolean("r_pvs", true),
        skybox = prefs.getBoolean("r_skybox", true),
        showPos = prefs.getBoolean("cl_showpos", true),
        volume = prefs.getFloat("volume", 0.80f).coerceIn(0.0f, 1.0f),
        mute = prefs.getBoolean("snd_mute", false),
        footsteps = prefs.getBoolean("snd_footsteps", true),
        hudDraw = prefs.getBoolean("hud_draw", true),
        crosshair = prefs.getBoolean("crosshair", true),
        drawViewmodel = prefs.getBoolean("r_drawviewmodel", true),
        rightHand = prefs.getBoolean("cl_righthand", true),
        playerName = prefs.getString("player_name", "Freeman") ?: "Freeman"
    )

    fun saveGameOptions(options: GameOptions) {
        prefs.edit()
            .putInt("default_fov", options.fov)
            .putFloat("sensitivity", options.sensitivity)
            .putBoolean("m_invert_y", options.invertY)
            .putInt("r_texture_filter", options.textureFilter)
            .putInt("r_anisotropy", options.anisotropy)
            .putFloat("r_overbright", options.overbright)
            .putInt("sv_gravity", options.gravity)
            .putInt("sv_maxspeed", options.maxSpeed)
            .putBoolean("gl_vsync", options.vsync)
            .putInt("fps_max", options.fpsMax)
            .putBoolean("r_fullbright", options.fullbright)
            .putBoolean("r_pvs", options.pvs)
            .putBoolean("r_skybox", options.skybox)
            .putBoolean("cl_showpos", options.showPos)
            .putFloat("volume", options.volume)
            .putBoolean("snd_mute", options.mute)
            .putBoolean("snd_footsteps", options.footsteps)
            .putBoolean("hud_draw", options.hudDraw)
            .putBoolean("crosshair", options.crosshair)
            .putBoolean("r_drawviewmodel", options.drawViewmodel)
            .putBoolean("cl_righthand", options.rightHand)
            .putString("player_name", options.playerName)
            .apply()
    }

    fun loadBotConfig(): BotConfig = BotConfig(
        botQuota = prefs.getInt("bot_quota", 6).coerceIn(0, 32),
        botDifficulty = prefs.getInt("bot_difficulty", 1).coerceIn(0, 3),
        botDebug = prefs.getInt("bot_debug", 0).coerceIn(0, 3),
        botAggression = prefs.getFloat("bot_aggression", 0.5f).coerceIn(0.0f, 1.0f),
        botTeamwork = prefs.getFloat("bot_teamwork", 0.6f).coerceIn(0.0f, 1.0f),
        customBotNames = prefs.getString("custom_bot_names", "") ?: ""
    )

    fun saveBotConfig(config: BotConfig) {
        prefs.edit()
            .putInt("bot_quota", config.botQuota.coerceIn(0, 32))
            .putInt("bot_difficulty", config.botDifficulty.coerceIn(0, 3))
            .putInt("bot_debug", config.botDebug.coerceIn(0, 3))
            .putFloat("bot_aggression", config.botAggression.coerceIn(0.0f, 1.0f))
            .putFloat("bot_teamwork", config.botTeamwork.coerceIn(0.0f, 1.0f))
            .putString("custom_bot_names", config.customBotNames)
            .apply()
    }

    fun loadTouchLayoutConfig(): TouchLayoutConfig = TouchLayoutConfig(
        controlScale = prefs.getFloat("touch_scale", 1.0f).coerceIn(0.6f, 1.5f),
        controlOpacity = prefs.getFloat("touch_opacity", 0.78f).coerceIn(0.25f, 1.0f),
        stickDeadzone = prefs.getFloat("touch_deadzone", 0.10f).coerceIn(0.02f, 0.35f),
        lookSensitivity = prefs.getFloat("touch_look_sens", 1.0f).coerceIn(0.5f, 2.5f),
        gyroEnabled = prefs.getBoolean("touch_gyro", false),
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
