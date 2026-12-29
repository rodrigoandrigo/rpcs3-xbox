// Standalone diagnostic only, using the actual VM and reservation writer.
DWORD diagnostic_vm_pin_check()
{
    try
    {
        const auto check=[](bool ok){if(!ok)throw std::runtime_error("VM mapping pin invariant failed" );};
        // Real FW validators: a LOCAL tile changes interpretation at the GPU,
        // never the address of CPU-visible LOCAL bytes used by the blit upload.
        struct local_fw_fixture : rsx::fw_device_state
        {
            void tile() { tiles[0] = GcmTileInfo{CELL_GCM_LOCATION_LOCAL,0,0x10000,512,0,0,0,true}; }
        };
        auto fw=std::make_unique<local_fw_fixture>();
        fw->local_mem_size=0x20000;fw->tile();
        const auto local=utils::address_range32::start_length(rsx::constants::local_mem_base+128,4096);
        {
            const auto guard=fw->read_tile_mapping();
            check(!guard.matches_linear_local_range(128,local));
            check(guard.matches_unowned_local_byte_range(128,local));
            check(!guard.matches_unowned_local_byte_range(129,local));
            check(!guard.matches_unowned_local_byte_range(0x1f000,
                utils::address_range32::start_length(rsx::constants::local_mem_base+0x1f000,8192)));
        }
        fw->iomap_table.ea[0].store(rsx::constants::local_mem_base);
        {const auto guard=fw->read_tile_mapping();check(!guard.matches_unowned_local_byte_range(128,local));}
        fw->iomap_table.ea[0].store(umax);
        vm::init();
        const u32 address=vm::alloc(0x10000,vm::video);
        check(address>=vm::mapped_range_pin::video_backing_base);
        u64 original=0;
        {
            const vm::mapped_range_pin pin(address,4096,true);
            check(pin && pin.read_private_video_backing_revisions(address,4096,std::span<u64>(&original,1)));
        }
        bool admitted=false,stable=false;
        {
            auto* slot=vm::alloc_range_lock();
            {
                const vm::writer_lock reservation(address,slot,128);
                check(vm::g_range_lock_bits[1].load()!=0 && vm::g_range_lock_bits[1].load()!=u64{umax});
                const vm::mapped_range_pin pin(address,4096,true);
                admitted=bool(pin);
                u64 revision=0;
                stable=pin && pin.read_private_video_backing_revisions(address,4096,std::span<u64>(&revision,1)) &&
                    revision==original && pin.prepare_host_write(address,4096);
                if(stable)std::memset(vm::get_super_ptr<std::byte>(address),0x6c,4096);
            }
            vm::free_range_lock(slot);
        }
        if(!admitted || !stable)
            throw std::runtime_error(fmt::format("VM mapping pin rejected a stable private page under an ordinary reservation writer (admitted=%u stable=%u)",admitted,stable));
        {
            const vm::writer_lock mapping_writer;
            const auto readers=vm::g_range_lock_bits[0].load();
            {
                const vm::mapped_range_pin admitted_local(address,4096,true);
                check(bool(admitted_local));
            }
            auto& active=*std::prev(std::end(vm::g_range_lock_set));
            active.store(address | (u64{4096}<<32));
            bool rejected=false;
            {const vm::mapped_range_pin overlapping(address,4096,true);rejected=!overlapping;}
            active.store(0);
            check(rejected && vm::g_range_lock_bits[0].load()==readers);
        }
        std::optional<vm::mapped_range_pin> held;
        held.emplace(address,4096,true);check(bool(*held));
        std::atomic<bool> completed=false;
        std::exception_ptr failure;
        std::thread unmapper([&]
        {
            try{check(vm::dealloc(address,vm::video)==0x10000);}catch(...){failure=std::current_exception();}
            completed=true;
        });
        const auto deadline=GetTickCount64()+5000;
        while(vm::g_range_lock_bits[1].load()!=u64{umax} && !completed && GetTickCount64()<deadline)std::this_thread::yield();
        const bool blocked=vm::g_range_lock_bits[1].load()==u64{umax} && !completed;
        held.reset();unmapper.join();
        if(failure)std::rethrow_exception(failure);
        check(blocked && completed);
        check(vm::falloc(address,0x10000,vm::video));
        {
            const vm::mapped_range_pin pin(address,4096,true);u64 revision=0;
            check(pin && pin.read_private_video_backing_revisions(address,4096,std::span<u64>(&revision,1)) && revision!=original);
        }
        check(vm::dealloc(address,vm::video)==0x10000);
        vm::close();
        fs::write_file(g_local_dir+"vm-pin-result.txt",fs::rewrite,std::string("VM_MAPPING_PIN_PASS: reservation coexistence; private LOCAL under unrelated global writer; overlapping map rejection; pinned unmap waits; remap changes identity; LOCAL tiled byte provenance and alias rejection\n"));
        return 0;
    }
    catch(const std::exception& error)
    {
        fs::write_file(g_local_dir+"vm-pin-result.txt",fs::rewrite,std::string("VM_MAPPING_PIN_FAIL: ")+error.what()+"\n");
        return 1;
    }
}

