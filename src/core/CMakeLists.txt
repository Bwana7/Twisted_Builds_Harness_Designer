# SPDX-License-Identifier: GPL-3.0-or-later
# tbh_core: model, calculations, BOM and file I/O. Links Qt6::Core ONLY.
add_library(tbh_core STATIC
    model/Harness.h model/Harness.cpp
    model/Fragment.h model/Fragment.cpp
    model/HarnessModel.h model/HarnessModel.cpp
    model/Library.h model/Library.cpp
    model/PinLabels.h model/PinLabels.cpp
    model/Queries.h model/Queries.cpp
    model/ModuleSheets.h model/ModuleSheets.cpp
    model/LayoutAttach.h model/LayoutAttach.cpp
    vehicle/VehiclePackage.h vehicle/VehiclePackage.cpp
    bom/Bom.h bom/Bom.cpp
    bom/BomCsv.h bom/BomCsv.cpp
    bom/BuildSheets.h bom/BuildSheets.cpp
    calc/Bulkhead.h calc/Bulkhead.cpp
    calc/Bundle.h calc/Bundle.cpp
    calc/Highlight.h calc/Highlight.cpp
    calc/PartFit.h calc/PartFit.cpp
    calc/WireLength.h calc/WireLength.cpp
    calc/WireRuns.h calc/WireRuns.cpp
    calc/VehicleRoute.h calc/VehicleRoute.cpp
    calc/VehicleFit.h calc/VehicleFit.cpp
    calc/PanelRouter.h calc/PanelRouter.cpp
    io/FileFormat.h
    io/HarnessJson.h io/HarnessJson.cpp
    io/Migrations.h io/Migrations.cpp
    io/PartsCsv.h io/PartsCsv.cpp
    io/TbhFile.h io/TbhFile.cpp
    io/ZipArchive.h io/ZipArchive.cpp
)
target_include_directories(tbh_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tbh_core PUBLIC Qt6::Core PRIVATE tbh_miniz)
target_compile_definitions(tbh_core PUBLIC TBH_APP_VERSION="${PROJECT_VERSION}")
tbh_set_warnings(tbh_core)
