find_package(glm CONFIG REQUIRED)
find_package(Bullet REQUIRED)
set(saba "${PROJECT_SOURCE_DIR}/src/third_party/saba")
set(mmd "${saba}/Saba/Model/MMD")
add_library(mmp_pmx STATIC OriginalModel.cpp
  ${saba}/Saba/Base/File.cpp ${saba}/Saba/Base/Path.cpp ${saba}/Saba/Base/UnicodeUtil.cpp ${saba}/Saba/Base/Singleton.cpp
  ${mmd}/PMXFile.cpp ${mmd}/PMXModel.cpp ${mmd}/MMDModel.cpp ${mmd}/MMDMaterial.cpp
  ${mmd}/MMDNode.cpp ${mmd}/MMDMorph.cpp ${mmd}/MMDPhysics.cpp ${mmd}/MMDIkSolver.cpp
  ${mmd}/VMDAnimation.cpp ${mmd}/SjisToUnicode.cpp)
target_include_directories(mmp_pmx PUBLIC "${PROJECT_SOURCE_DIR}/src/avatar" PRIVATE "${saba}" ${BULLET_INCLUDE_DIRS})
target_compile_definitions(mmp_pmx PRIVATE GLM_ENABLE_EXPERIMENTAL GLM_FORCE_CTOR_INIT NOMINMAX)
target_link_libraries(mmp_pmx PUBLIC MMP::Runtime3D PRIVATE Qt6::Core glm::glm ${BULLET_LIBRARIES})
if(MSVC)
  target_compile_options(mmp_pmx PRIVATE /utf-8 /bigobj)
endif()

if(UNIX AND NOT APPLE)
  foreach(dep IN LISTS BULLET_LIBRARIES)
    if(IS_ABSOLUTE "${dep}" AND dep MATCHES "\.so(\.|$)")
      file(REAL_PATH "${dep}" real_dep)
      install(FILES "${real_dep}" DESTINATION lib)
    endif()
  endforeach()
endif()
