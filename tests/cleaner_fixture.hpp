// Included by cleaner.cpp in the test build so the fixture uses the real walker.
#include <fstream>
void verifyCleanerFixture(){
    GUID guid{};wchar_t id[40]{};
    if(FAILED(CoCreateGuid(&guid))||!StringFromGUID2(guid,id,40))throw std::runtime_error("fixture id");
    auto qa=fs::canonical(L"build/qa");
    auto fixture=qa/id;
    if(!fs::create_directory(fixture))throw std::runtime_error("fixture directory");
    const auto inside=fixture/L"scan",outside=fixture/L"keep";
    fs::create_directory(inside);fs::create_directory(outside);
    auto removed=inside/L"eligible.log", held=inside/L"locked.log", excluded=inside/L"skip.txt", sentinel=outside/L"outside.log";
    auto link=inside/L"redirect";
    for(auto& path:{removed,held,excluded,sentinel}){
        std::ofstream out(path,std::ios::binary);if(!out.write("pulse",5))throw std::runtime_error("fixture write");
    }
    if(!CreateSymbolicLinkW(link.c_str(),outside.c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY))
        throw std::runtime_error("fixture symlink needs a local NTFS volume and permission");
    Handle lock(CreateFileW(held.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
    if(lock.get()==INVALID_HANDLE_VALUE)throw std::runtime_error("fixture lock");
    Root root{"fixture",inside,L".log"};
    Count preview;examine(root,false,preview);
    if(preview.bytes!=10 || preview.files!=2 || preview.skipped!=1)throw std::runtime_error("preview crossed a reparse point or lost a file");
    Count candidates;
    Preview listing;
    examine(root,false,candidates,&listing);
    if(candidates.files!=1||candidates.skipped!=2||listing.entries.size()!=1||
        listing.entries[0]["name"]!="eligible.log"||listing.entries[0]["bytes"]!=5||!fs::exists(removed))
        throw std::runtime_error("Cleanup preview counted an ineligible file or changed the fixture");
    Count nextCount;
    Preview nextPage{1};
    examine(root,false,nextCount,&nextPage);
    if(!nextPage.entries.empty()||nextCount.files!=1)throw std::runtime_error("Cleanup preview pagination failed");
    Count actual;examine(root,true,actual);
    if(actual.bytes!=5 || actual.files!=1 || actual.skipped!=2 || fs::exists(removed) ||
        !fs::exists(held) || !fs::exists(excluded) || !fs::exists(sentinel))
        throw std::runtime_error("cleaner boundaries, extension filter or sharing checks failed");
    lock.reset();
    for(auto& path:{link,held,excluded,sentinel,inside,outside,fixture})fs::remove(path);
}
