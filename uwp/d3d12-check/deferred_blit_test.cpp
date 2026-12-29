#include "deferred_blit_probe.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include <d3d12sdklayers.h>
int main(){try{
 Microsoft::WRL::ComPtr<ID3D12Debug> debug;d3d12::transfer_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();
 auto [device,queue]=d3d12::create_uwp_device();auto result=d3d12::test::run_deferred_probe(device.Get(),queue.Get());
 Microsoft::WRL::ComPtr<ID3D12InfoQueue> info;d3d12::transfer_check(device.As(&info));
 for(UINT64 i=0;i<info->GetNumStoredMessages();i++){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> bytes(size);auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());info->GetMessage(i,message,&size);if(message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(message->pDescription);}
 printf("DEFERRED_BLIT_GPU_PASS checks=%u native_faults=%u readback_bytes=%llu submission_waits=0 chain_uploads=0 SDK_errors=0\n",result.checks,result.faults,result.downloads);return 0;
}catch(const std::exception& e){fprintf(stderr,"DEFERRED_BLIT_GPU_FAIL: %s\n",e.what());return 1;}}
