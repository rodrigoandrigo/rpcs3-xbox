#include "uwp_pso_library_check.inc"
#include "uwp_menu_regression.inc"
#include "uwp_vm_pin_check.inc"
#include "uwp_surface_batch_check.inc"
// Included only in the standalone diagnostic build, inside the shell namespace.
HANDLE diagnostic_crash_file = INVALID_HANDLE_VALUE;
LPTOP_LEVEL_EXCEPTION_FILTER diagnostic_previous_filter = nullptr;
LONG WINAPI diagnostic_crash_filter(EXCEPTION_POINTERS* exception)
{
    char text[4096];
    const auto* record = exception->ExceptionRecord;
    const auto* context = exception->ContextRecord;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    int size = std::snprintf(text, sizeof(text),
        "exception=%08lx rip=%llx exe_base=%llx rva=%llx address=%llx access=%llu\nrax=%llx rcx=%llx rdx=%llx r8=%llx r9=%llx rsp=%llx\nstack:",
        record->ExceptionCode, context->Rip, base, context->Rip-base,
        record->NumberParameters>1 ? record->ExceptionInformation[1] : 0,
        record->NumberParameters ? record->ExceptionInformation[0] : 0,
        context->Rax, context->Rcx, context->Rdx, context->R8, context->R9, context->Rsp);
    MEMORY_BASIC_INFORMATION page{};
    if(record->NumberParameters>1&&VirtualQuery(reinterpret_cast<void*>(record->ExceptionInformation[1]),&page,sizeof(page)))
        size+=std::snprintf(text+size,sizeof(text)-size,"memory: state=%lx protect=%lx type=%lx allocation=%p region=%p bytes=%llx\n",page.State,page.Protect,page.Type,page.AllocationBase,page.BaseAddress,static_cast<unsigned long long>(page.RegionSize));
    void* frames[32];
    const auto count = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
    for (USHORT i=0; i<count && size<3500; ++i)
        size += std::snprintf(text+size,sizeof(text)-size," %llx",reinterpret_cast<uintptr_t>(frames[i])-base);
    size += std::snprintf(text+size,sizeof(text)-size,"\n");
    DWORD written;
    WriteFile(diagnostic_crash_file,text,size,&written,nullptr);
    FlushFileBuffers(diagnostic_crash_file);
    return EXCEPTION_CONTINUE_SEARCH;
}
LONG WINAPI diagnostic_unhandled_filter(EXCEPTION_POINTERS* exception)
{
    diagnostic_crash_filter(exception);
    return diagnostic_previous_filter ? diagnostic_previous_filter(exception) : EXCEPTION_CONTINUE_SEARCH;
}
LONG WINAPI diagnostic_native_fault(EXCEPTION_POINTERS* exception)
{
    if (exception->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
        exception->ExceptionRecord->NumberParameters > 1 &&
        !vm::try_get_addr(reinterpret_cast<u8*>(exception->ExceptionRecord->ExceptionInformation[1])).second)
        diagnostic_crash_filter(exception);
    return EXCEPTION_CONTINUE_SEARCH;
}
void diagnostic_cpu_snapshot()
{
    fs::write_file(g_local_dir+"cpu-snapshot.json",fs::rewrite,std::string("{\"intrusive_diagnostics\":true,\"threads_paused\":true}\n"));
    std::string text="Diagnostic snapshot: CPU threads paused; exclude this run from FPS comparisons.\n";
    cpu_thread::suspend_all(nullptr,{},[&]
    {
        idm::select<named_thread<ppu_thread>>([&](u32,ppu_thread& thread)
        {
            fmt::append(text,"Thread name: %s\n",thread.get_name());
            thread.dump_all(text);
            // Sample pointer targets while all guest CPU writers are paused.
            // Bounded, read-only data helps distinguish a stalled queue from
            // slow progress without changing guest registers or synchronization.
            for(u32 reg=0;reg<32;++reg)
            {
                const u64 value=thread.gpr[reg];
                if(value>UINT32_MAX || !vm::check_addr(static_cast<u32>(value),vm::page_readable,128))continue;
                const u32 address=static_cast<u32>(value);
                fmt::append(text,"Pointer r%u at 0x%08x:\n",reg,address);
                for(u32 offset=0;offset<128;offset+=16)
                {
                    fmt::append(text,"%08x:",address+offset);
                    for(u32 byte=0;byte<16;++byte)fmt::append(text," %02x",vm::read8(address+offset+byte));
                    text+='\n';
                }
            }
            text+='\n';
        });
        idm::select<named_thread<spu_thread>>([&](u32 id,spu_thread& thread)
        {
            fmt::append(text,"Thread name: %s\n",thread.get_name());
            thread.dump_all(text);text+='\n';
            fs::write_file(fmt::format("%scpu-snapshot-spu-%08x.bin",g_local_dir,id),fs::rewrite,
                reinterpret_cast<const char*>(thread.ls),SPU_LS_SIZE);
        });
        idm::select<lv2_obj,lv2_cond>([&](u32 id,lv2_cond& condition)
        {
            const auto* waiter=atomic_storage<ppu_thread*>::load(condition.sq);
            const u32 owner=condition.mutex?condition.mutex->control.load().owner:0;
            fmt::append(text,"Condition id=0x%x name=0x%llx mutex=0x%x owner=0x%x waiter=0x%x\n",
                id,condition.name,condition.mtx_id,owner,waiter?waiter->id:0);
        });
    });
    if(const auto rsx=rsx::get_current_renderer();rsx&&rsx->ctrl)
    {
        rsx::eng_lock lock(rsx);
        fmt::append(text,"\nRSX get=0x%x put=0x%x semaphore=0x%x cmd=0x%x\n",+rsx->ctrl->get,+rsx->ctrl->put,rsx->last_sema_addr,rsx->last_sema_cmd);
        rsx->zcull().dump_state(text);
    }
    fs::write_file(g_local_dir+"cpu-snapshot.txt",fs::rewrite,text);
}
DWORD diagnostic_gameplay_session()
{
    diagnostic_crash_file = CreateFileA((g_local_dir+"native-crash.txt").c_str(), GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    ensure(diagnostic_crash_file!=INVALID_HANDLE_VALUE);
    diagnostic_previous_filter = SetUnhandledExceptionFilter(diagnostic_unhandled_filter);
    // The core first services recoverable lazy shared-memory faults. Record
    // native faults only after it declines them, not as first-chance crashes.
    AddVectoredExceptionHandler(0, diagnostic_native_fault);
    if(fs::is_file(g_local_dir+"surface_batch_check"))
    {
        const DWORD result=diagnostic_surface_batch_check();
        fs::write_file(g_local_dir+"session.done",fs::rewrite,std::string("COMPLETED\n"));
        std::fflush(nullptr);logs::listener::sync_all();ExitProcess(result);
    }
    if(fs::is_file(g_local_dir+"vm_pin_check"))
    {
        const DWORD result=diagnostic_vm_pin_check();
        fs::write_file(g_local_dir+"session.done",fs::rewrite,std::string("COMPLETED\n"));
        std::fflush(nullptr);logs::listener::sync_all();ExitProcess(result);
    }
    if (fs::is_file(g_local_dir+"pso_library_check"))
    {
        for(unsigned n=0;n<32;++n)
        {
            utils::shm memory(0x10000,utils::shm::lazy_commit);
            volatile u8* self=ensure(memory.map_self());
            self[16]=static_cast<u8>(n);self[65535]=static_cast<u8>(n^0xa5);
            auto* alias=ensure(memory.map(nullptr));
            ensure(alias[16]==n && alias[65535]==(n^0xa5));
            memory.unmap(alias);
        }
        LARGE_INTEGER recorded{};ensure(GetFileSizeEx(diagnostic_crash_file,&recorded) && recorded.QuadPart==0);
        sys_log.success("NATIVE_LAZY_RECOVERY_PASS: 32 host-first-touch mappings recovered without false crash records");
        const DWORD result=diagnostic_pipeline_library_check();
        // All test-owned COM resources have been released. Match the isolated
        // gameplay harness exit, without unrelated host/CRT shutdown paths.
        fs::write_file(g_local_dir+"session.done",fs::rewrite,std::string("COMPLETED\n"));
        std::fflush(nullptr);
        logs::listener::sync_all();
        ExitProcess(result);
    }
    const auto spec = [](const char* name) { return fmt::trim(fs::file(g_local_dir + name).to_string(), " \t\r\n"); };
    const std::string firmware = spec("firmware.path");
    const std::string package = spec("game.path");
    sys_log.always()("DIAGNOSTIC: isolated renderer session, no XAML, physical input or telemetry");
    if (!fs::is_file(g_local_dir + "firmware.ready"))
    {
        uwp_firmware::progress progress;
        const std::string error = uwp_firmware::install(firmware, progress);
        if (!error.empty())
        {
            fs::write_file(g_local_dir + "failure.txt", fs::rewrite, error);
            return 20;
        }
        fs::write_file(g_local_dir + "firmware.ready", fs::rewrite, progress.version);
        Emu.Init();
    }
    std::deque<package_reader> readers;
    readers.emplace_back(package);
    if (!readers.front().is_valid()) return 21;
    const std::string title_id(psf::get_string(readers.front().get_psf(), "TITLE_ID"));
    const std::string title(psf::get_string(readers.front().get_psf(), "TITLE"));
    if (title_id.size() != 9) return 22;
    std::string target = rpcs3::utils::get_hdd0_dir() + "game/" + title_id + "/";
    if (!fs::is_file(target + "USRDIR/EBOOT.BIN"))
    {
        std::deque<std::string> bootables;
        package_install_result result{};
        named_thread worker("Diagnostic PKG", [&]() { result = package_reader::extract_data(readers, bootables, false); });
        worker();
        if (result.error != package_install_result::error_type::no_error) return 23;
    }
    fs::write_file(g_local_dir + "title.txt", fs::rewrite, title_id + "\n" + title);
    if (fs::is_file(g_local_dir + "boot.path")) target = spec("boot.path");
    g_cfg.video.renderer.set(video_renderer::d3d12);
    std::string backend_name="d3d12";
#ifdef HAVE_VULKAN
    if(fs::is_file(g_local_dir+"vulkan_renderer")){g_cfg.video.renderer.set(video_renderer::vulkan);backend_name="vulkan";}
#endif
    if(fs::is_file(g_local_dir+"null_renderer")){g_cfg.video.renderer.set(video_renderer::null);backend_name="null";}
    fs::write_file(g_local_dir+"renderer.backend",fs::rewrite,backend_name);
#ifdef HAVE_VULKAN
    if(backend_name=="vulkan")
    {
        // This entry point is never packaged. Load the selected diagnostic
        // driver explicitly; LoadPackagedLibrary requires package identity.
        using loader_fn=HMODULE(WINAPI*)(LPCWSTR,HANDLE,DWORD);
        const auto loader=reinterpret_cast<loader_fn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"LoadLibraryExW"));
        const std::string utf8_path=fs::is_file(g_local_dir+"vulkan-driver.path")?spec("vulkan-driver.path"):get_package_dir()+"vulkan_dzn.dll";
        std::wstring path(utf8_path.size()+1,L'\0');
        if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8_path.c_str(),-1,path.data(),static_cast<int>(path.size())))return 27;
        const auto module=loader?loader(path.c_str(),nullptr,0x100|0x800):nullptr;
        if(!module || !uwp_vkshim_bind_diagnostic_driver(module))
        {
            fs::write_file(g_local_dir+"failure.txt",fs::rewrite,fmt::format("Standalone Vulkan driver preload failed: %u",GetLastError()));
            return 27;
        }
    }
#endif
    g_cfg.video.debug_output.set(fs::is_file(g_local_dir + "gpu_debug"));
    g_cfg.video.log_programs.set(fs::is_file(g_local_dir + "dump_shaders"));
    if (g_cfg.video.log_programs) fs::create_path(fs::get_cache_dir()+"shaderlog/");
    const bool xaudio=fs::is_file(g_local_dir+"audio-xaudio2");
    g_cfg.audio.renderer.set(xaudio?audio_renderer::xaudio:audio_renderer::null);
    if(xaudio)g_cfg.audio.volume.set(0); // Silence only the isolated emulator, not Windows volume.
    fs::write_file(g_local_dir+"audio.backend",fs::rewrite,std::string(xaudio?"xaudio2":"null"));
    g_cfg.net.net_active.set(np_internet_status::disabled);
    g_cfg.video.perf_overlay.enabled.set(fs::is_file(g_local_dir+"native-overlays"));
    g_cfg.core.llvm_threads.set(4);
    if(fs::is_file(g_local_dir+"spu-block-size"))
    {
        const auto size=spec("spu-block-size");
        if(size=="safe")g_cfg.core.spu_block_size.set(spu_block_size_type::safe);
        else if(size=="mega")g_cfg.core.spu_block_size.set(spu_block_size_type::mega);
        else if(size=="giga")g_cfg.core.spu_block_size.set(spu_block_size_type::giga);
        else return 26;
    }
    fs::write_file(g_local_dir+"spu-block-size.actual",fs::rewrite,fmt::format("%s",g_cfg.core.spu_block_size.get()));
    if(fs::is_file(g_local_dir+"savestate-compatible"))g_cfg.savestate.compatible_mode.set(true);
    g_cfg.core.libraries_control.set_set({});
    Emulator::SaveSettings(g_cfg.to_string(), {});
    const u64 boot_start = GetTickCount64();
    std::atomic<bool> sampling{true};
    std::atomic<u64> run_start{0};
    std::thread sampler([&]()
    {
        FILE* csv = std::fopen((g_local_dir + "samples.csv").c_str(), "w");
        if (!csv) return;
        std::fputs("boot_seconds,running_seconds,frames,delta_frames,interval_seconds,fps,width,height,cpu_seconds,working_set_bytes,private_bytes,state\n", csv);
        fs::create_path(g_local_dir + "frames/");
        u64 previous_time = boot_start, previous_frames = 0, next_capture = boot_start;
        std::vector<u8> pixels;
        Microsoft::WRL::ComPtr<ID3D11Device> gpu_device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> gpu_context;
        if(gpu_presentation_allowed())
        {
            const HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&gpu_device,nullptr,&gpu_context);
            if(FAILED(hr)){sys_log.error("GPU test host creation failed: 0x%x",u32(hr));sampling=false;std::fclose(csv);return;}
        }
        while (sampling)
        {
            const u64 now = GetTickCount64();
            if(fs::is_file(g_local_dir+"capture.request")){fs::remove_file(g_local_dir+"capture.request");next_capture=0;}
            if (Emu.IsRunning() && !run_start)
            {
                run_start = now;
                fs::write_file(g_local_dir + "running-start-ms", fs::rewrite, std::to_string(now));
            }
            u64 frames;
            u32 width, height;
            pixels.clear(); // Retain capture capacity outside the frame mutex.
            if(gpu_device)
            {
                update_diagnostic_gpu(gpu_device.Get(),gpu_context.Get(),now>=next_capture,pixels);
            }
            {
                std::lock_guard lock(g_frame_mutex);
                frames = g_frame_serial;
                width = g_frame_width;
                height = g_frame_height;
                if (!gpu_device && now >= next_capture && frames && g_frame_pixels.size() == usz{width} * height * 4)
                    pixels = g_frame_pixels;
            }
            FILETIME created{}, exited{}, kernel{}, user{};
            GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
            const auto ticks = [](FILETIME f) { return (u64{f.dwHighDateTime} << 32) | f.dwLowDateTime; };
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
            const double interval = std::max<u64>(now - previous_time, 1) / 1000.;
            std::fprintf(csv, "%.3f,%.3f,%llu,%llu,%.3f,%.3f,%u,%u,%.6f,%llu,%llu,%u\n",
                (now - boot_start) / 1000., run_start ? (now - run_start.load()) / 1000. : -1.,
                frames, frames - previous_frames, interval, (frames - previous_frames) / interval,
                width, height, (ticks(kernel) + ticks(user)) / 1.e7,
                static_cast<u64>(memory.WorkingSetSize), static_cast<u64>(memory.PrivateUsage), static_cast<u32>(Emu.GetStatus()));
            std::fflush(csv);
            if (!pixels.empty())
            {
                for (usz i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i+2]);
                const std::string path = fmt::format("%sframes/t_%06u.png", g_local_dir, static_cast<u32>((now - boot_start) / 1000));
                stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4);
                next_capture = now + 5000;
            }
            previous_time = now;
            previous_frames = frames;
            Sleep(gpu_device?16:1000);
        }
        std::fclose(csv);
    });
    if(fs::is_file(g_local_dir+"menu-actions"))
    {
        fs::write_file(g_local_dir+"autoboot",fs::rewrite,std::string("diagnostic"));
        uwp_frontend::init({g_local_dir,get_package_dir(),[](std::function<void()> fn)
        {g_emu_callbacks.call_from_main_thread(std::move(fn),nullptr);}, {}});
    }
    const auto result = Emu.BootGame(target, "", false);
    if (result != game_boot_result::no_errors)
    {
        sampling = false;
        sampler.join();
        fs::write_file(g_local_dir + "failure.txt", fs::rewrite, fmt::format("BootGame: %s", result));
        std::fflush(nullptr);
    logs::listener::sync_all();
        return 24;
    }
    const u64 duration = std::strtoull(spec("duration").c_str(), nullptr, 10) * 1000;
    const u64 startup_seconds = fs::is_file(g_local_dir + "startup-duration")
        ? std::strtoull(spec("startup-duration").c_str(), nullptr, 10) : 600;
    const u64 startup_duration = std::clamp<u64>(startup_seconds, 15, 7200) * 1000;
    auto menu_actions=diagnostic_menu_actions();
    usz menu_index=0;
    u64 menu_delay=0;
    u64 next_control_poll=0,next_graphics_report=0;
    if(!menu_actions.empty())fs::write_file(g_local_dir+"menu-timeline.csv",fs::rewrite,std::string("action,begin_ms,end_ms\n"));
    while ((run_start ? GetTickCount64() - run_start.load() < duration+menu_delay
                      : GetTickCount64() - boot_start < startup_duration) && g_state != shell_state::failed)
    {
        const u64 now=GetTickCount64();
        if (now>=next_control_poll)
        {
            next_control_poll=now+250;
            if (fs::is_file(g_local_dir+"stop.request")) break;
            if(fs::file request{g_local_dir+"menu.request",fs::read})
            {
                const std::string action=request.to_string();request.close();
                fs::remove_file(g_local_dir+"menu.request");
                try {diagnostic_menu_action_run(action);run_main_thread_queue();fs::write_file(g_local_dir+"menu.reply.tmp",fs::rewrite,std::string("OK\n")+action);}
                catch(const std::exception& e){fs::write_file(g_local_dir+"menu.reply.tmp",fs::rewrite,std::string("ERROR\n")+e.what());}
                fs::rename(g_local_dir+"menu.reply.tmp",g_local_dir+"menu.reply",true);
            }
            if(fs::is_file(g_local_dir+"cpu-snapshot.request"))
            {
                fs::remove_file(g_local_dir+"cpu-snapshot.request");
                diagnostic_cpu_snapshot();
            }
        }
        run_main_thread_queue();
        if(now>=next_graphics_report){save_graphics_diagnostic();next_graphics_report=now+5000;}
        while(run_start && menu_index<menu_actions.size() && GetTickCount64()>=run_start.load() && GetTickCount64()-run_start.load()>=menu_actions[menu_index].at_ms+menu_delay)
        {
            const auto action_start=GetTickCount64();
            try {diagnostic_menu_action_run(menu_actions[menu_index++].name);}

            catch(const std::exception& error)
            {
                fs::write_file(g_local_dir+"failure.txt",fs::rewrite,std::string(error.what()));
                g_state=shell_state::failed;break;
            }
            const auto action_end=GetTickCount64();
            fs::file timeline(g_local_dir+"menu-timeline.csv",fs::write+fs::append+fs::create);
            timeline.write(fmt::format("%s,%llu,%llu\n",menu_actions[menu_index-1].name,action_start-boot_start,action_end-boot_start));
            const auto elapsed=action_end-action_start;
            if(elapsed>250)menu_delay+=elapsed;
        }
        Sleep(10);
    }
    sampling = false;
    sampler.join();
    save_graphics_diagnostic();
    std::fflush(nullptr);
    logs::listener::sync_all();
    const bool failed = g_state == shell_state::failed;
    fs::write_file(g_local_dir + "session.done", fs::rewrite, std::string(failed ? "FAILED" : "COMPLETED"));
    // The harness owns this process tree. Avoid unrelated application exit/UI paths.
    ExitProcess(failed ? 25 : 0);
}
