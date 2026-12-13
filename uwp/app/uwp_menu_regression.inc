// Script actions use the same frontend callbacks as the menu, on its owned
// emulator thread. No window activation, physical input or package installation.
#define MENU_CHECK(condition) do {if(!(condition))throw std::runtime_error("Menu check failed: " #condition);} while(false)
struct diagnostic_menu_action {u64 at_ms;std::string name;};
std::shared_ptr<atomic_t<u32>> diagnostic_ppu_hint;
std::vector<diagnostic_menu_action> diagnostic_menu_actions()
{
    std::vector<diagnostic_menu_action> out;
    if(fs::file file{g_local_dir+"menu-actions",fs::read})
    {
        std::istringstream stream(file.to_string());
        unsigned seconds;std::string name;
        while(stream>>seconds>>name)out.push_back({u64(seconds)*1000,std::move(name)});
    }
    return out;
}
template <typename Predicate> void diagnostic_menu_wait(Predicate ready,const char* description)
{
    const auto deadline=GetTickCount64()+120000;
    while(!ready())
    {
        if(g_state==shell_state::failed||GetTickCount64()>=deadline)
            throw std::runtime_error(std::string("Menu wait failed: ")+description);
        run_main_thread_queue();Sleep(10);
    }
}
void diagnostic_menu_action_run(const std::string& name)
{
    sys_log.notice("MENU_TEST_BEGIN: %s",name);
    if(name=="catalog")fs::write_file(g_local_dir+"menu-catalog.json",fs::rewrite,uwp_frontend::diagnostic_menu_catalog());
    else if(name=="shader_hint_event")rsx::overlays::show_shader_compile_notification();
    else if(name=="ppu_hint_event")diagnostic_ppu_hint=rsx::overlays::show_ppu_compile_notification();
    else if(name=="ppu_hint_clear"){if(diagnostic_ppu_hint)*diagnostic_ppu_hint=0;diagnostic_ppu_hint.reset();}
    else if(name=="pressure_hint_event"||name=="limiter_hint_event")
    {
        std::lock_guard lock(pad::g_pad_mutex);auto* thread=pad::get_pad_thread(true);MENU_CHECK(thread);
        auto& controller=thread->GetPads()[0];MENU_CHECK(controller);
        const bool pressure=name=="pressure_hint_event";
        auto& index=pressure?controller->m_pressure_intensity_button_index:controller->m_analog_limiter_button_index;
        const auto previous=index;
        Button button;button.m_key_combos={{1}};controller->m_buttons.push_back(button);index=s32(controller->m_buttons.size()-1);
        if(pressure)controller->get_pressure_intensity_button_active(true,0);else controller->get_analog_limiter_button_active(true,0);
        controller->m_buttons.back().m_pressed=true;
        if(pressure)controller->get_pressure_intensity_button_active(true,0);else controller->get_analog_limiter_button_active(true,0);
        controller->m_buttons.back().m_pressed=false;
        if(pressure)controller->get_pressure_intensity_button_active(true,0);else controller->get_analog_limiter_button_active(true,0);
        index=previous;controller->m_buttons.pop_back();
    }
    else if(name=="canvas_4_3")MENU_CHECK(SUCCEEDED(rpcs3_core_set_d3d12_postprocess(0,1280,960)));
    else if(name=="canvas_default")MENU_CHECK(SUCCEEDED(rpcs3_core_set_d3d12_postprocess(0,0,0)));
    else if(name.starts_with("setting/"))
    {
        MENU_CHECK(Emu.IsPaused());
        const auto split=name.find('/',8);MENU_CHECK(split!=std::string::npos);
        uwp_frontend::set_setting(std::stoul(name.substr(8,split-8)),std::stoul(name.substr(split+1)));
        run_main_thread_queue();
    }
    else if(name=="pause")uwp_frontend::set_paused(true);
    else if(name=="resume")uwp_frontend::set_paused(false);
    else if(name=="assert_paused")diagnostic_menu_wait([]{return Emu.IsPaused();},"paused");
    else if(name=="assert_running")diagnostic_menu_wait([]{return Emu.IsRunning()&&d3d12::runtime::produced>0;},"running with frames");
    else if(name=="assert_stopped")diagnostic_menu_wait([]{return Emu.IsStopped();},"stopped");
    else if(name=="native_refresh")
    {
        MENU_CHECK(Emu.IsPaused());
        if(auto* rsx=rsx::get_current_renderer())
        {
            rsx::display_flip_info_t info{};
            MENU_CHECK(!rsx->renderer()->present_frame(info)); // Synthetic refresh must not submit guest commands.
        }
    }
    else if(name=="overlay_off"||name=="overlay_on"||name=="overlay_graphs"||name=="overlay_layout")
    {
        MENU_CHECK(Emu.IsPaused());
        const auto settings=uwp_frontend::get_settings();
        for(u32 i=0;i<settings.size();++i)
        {
            const auto& setting=settings[i];
            if(setting.label=="Stats overlay"&&(name=="overlay_off"||name=="overlay_on"))
                uwp_frontend::set_setting(i,name=="overlay_on"?1:0);
            if(name=="overlay_graphs"&&(setting.label=="Framerate graph"||setting.label=="Frame time graph"))
                uwp_frontend::set_setting(i,1);
            if(name=="overlay_layout"&&(setting.label=="Position"||setting.label=="Font size"))
                uwp_frontend::set_setting(i,(setting.current+1)%setting.values.size());
        }
        run_main_thread_queue();
        if(name=="overlay_on"||name=="overlay_off")MENU_CHECK(g_cfg.video.perf_overlay.enabled.get()==(name=="overlay_on"));
    }
    else if(name=="settings")
    {
        MENU_CHECK(Emu.IsPaused());
        fs::write_file(g_local_dir+"pause-settings.json",fs::rewrite,uwp_frontend::diagnostic_pause_settings());
        const auto settings=uwp_frontend::get_settings();
        for(u32 i=0;i<settings.size();++i)
        {
            const auto& setting=settings[i];
            if(!setting.pause_only||setting.values.size()<2)continue;
            if(setting.label=="Volume"||setting.label=="Frame limit"||setting.label=="Anisotropic filter"||setting.label=="Resolution scale")
            {
                const auto scale=g_cfg.video.resolution_scale_percent.get();
                const auto current=setting.current;
                uwp_frontend::set_setting(i,(current+1)%setting.values.size());
                if(setting.label=="Resolution scale")MENU_CHECK(g_cfg.video.resolution_scale_percent.get()==scale);
                uwp_frontend::set_setting(i,current);
                MENU_CHECK(uwp_frontend::get_settings()[i].current==current);
            }
        }
    }
    else if(name=="screenshot")uwp_frontend::take_screenshot();
    else if(name=="trophies")
    {
        const bool available=uwp_frontend::has_trophies();
        fs::write_file(g_local_dir+"trophies-availability.txt",fs::rewrite,std::string(available?"available":"unavailable"));
        if(available){uwp_frontend::open_trophies();MENU_CHECK(uwp_frontend::get_screen().has_value());uwp_frontend::screen_close();}
    }
    else if(name=="friends") {uwp_frontend::open_friends();MENU_CHECK(uwp_frontend::get_screen().has_value());uwp_frontend::screen_close();}
    else if(name=="load_list") {uwp_frontend::open_load_state();MENU_CHECK(uwp_frontend::get_screen().has_value());uwp_frontend::screen_close();}
    else if(name=="save")uwp_frontend::save_state();
    else if(name=="assert_save_failure")
    {
        MENU_CHECK(fs::is_file(g_local_dir+"save-state-failure.txt"));MENU_CHECK(Emu.IsRunning());
        MENU_CHECK(uwp_frontend::take_pending_dialog().has_value());
    }
    else if(name=="assert_save")diagnostic_menu_wait([]{return uwp_frontend::has_save_states();},"saved state available after reboot");
    else if(name=="load")MENU_CHECK(uwp_frontend::load_state(1));
    else if(name=="restart")uwp_frontend::restart_game();
    else if(name=="diagnostics")fs::write_file(g_local_dir+"menu-runtime.json",fs::rewrite,d3d12::runtime::json());
    else if(name=="stop")uwp_frontend::stop_game();
    else fmt::throw_exception("Unknown menu test action: %s",name);
    if(fs::file f{g_local_dir+"menu-events.txt",fs::write+fs::create+fs::append})f.write(name+"\n");
    sys_log.success("MENU_TEST_DISPATCHED: %s",name);
}

#undef MENU_CHECK
