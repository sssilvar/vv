set(root "${CMAKE_CURRENT_BINARY_DIR}/extension test")
file(REMOVE_RECURSE "${root}")
set(ENV{VV_EXTENSION_DIR} "${root}/installed")
set(repo "${root}/repo")
file(MAKE_DIRECTORY "${repo}/copy" "${repo}/bad")

function(check expected)
  execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${repo}"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr TIMEOUT 5)
  if(NOT result STREQUAL expected)
    message(FATAL_ERROR "${ARGN} returned ${result}: ${stdout} ${stderr}")
  endif()
  set(output "${stdout}" PARENT_SCOPE)
endfunction()

file(WRITE "${repo}/copy/vv-extension.json"
  "{\"name\":\"copy\",\"command\":[\"${CMAKE_COMMAND}\",\"-E\",\"copy\"]}")
file(WRITE "${repo}/bad/vv-extension.json" [[{"name":"../escape","command":["echo"]}]])
check(1 "${VV}" extension install "${repo}" ../)
check(1 "${VV}" extension install "${repo}" bad)
set(originalPath "$ENV{PATH}")
if(GIT)
  check(0 "${GIT}" init -q)
  check(0 "${GIT}" add .)
  check(0 "${GIT}" -c user.name=Test -c user.email=test@example.org -c commit.gpgSign=false
    commit -qm "test: create synthetic extensions")
  file(TO_CMAKE_PATH "${repo}" url)
  # FindGit can locate Git outside PATH. vv runs it by name.
  get_filename_component(gitDir "${GIT}" DIRECTORY)
  if(WIN32)
    set(url "/${url}")
    set(ENV{PATH} "${gitDir};${originalPath}")
  else()
    set(ENV{PATH} "${gitDir}:${originalPath}")
  endif()
  check(0 "${VV}" extension install "file://${url}" copy)
  check(0 "${VV}" extension remove copy)
endif()

if(UNIX)
  set(ENV{PATH} "${root}")
endif()
file(WRITE "${repo}/copy/local-only" "not committed")
check(0 "${VV}" extension install "${repo}" copy)
check(1 "${VV}" extension install copy)
check(1 "${VV}" extension remove ../repo/copy)
check(1 "${VV}" extension remove "${repo}/copy")
if(UNIX)
  file(MAKE_DIRECTORY "${repo}/alias")
  file(WRITE "${repo}/alias/vv-extension.json" [[{"name":"alias","command":["unused"]}]])
  file(CREATE_LINK "${repo}/alias" "${root}/installed/alias" SYMBOLIC)
  check(1 "${VV}" extension remove alias)
  if(NOT EXISTS "${repo}/alias/vv-extension.json")
    message(FATAL_ERROR "Removal followed a symbolic link")
  endif()
endif()
if(NOT EXISTS "${root}/installed/copy/local-only")
  message(FATAL_ERROR "Local install ignored the working files")
endif()
set(ENV{PATH} "${originalPath}")
check(0 "${VV}" extension list)
if(NOT output MATCHES "^copy")
  message(FATAL_ERROR "Missing installed extension: ${output}")
endif()

set(mesh [[# vtk DataFile Version 3.0
Synthetic triangle
ASCII
DATASET POLYDATA
POINTS 3 float
0 0 0 1 0 0 0 1 0
POLYGONS 1 4
3 0 1 2
]])
file(WRITE "${repo}/input & mesh.vtk" "${mesh}")
file(RENAME "${repo}/copy" "${repo}/uncommitted copy")
check(0 "${VV}" extension run "./uncommitted copy" "input & mesh.vtk" "preview.vtk")
check(0 "${VV}" extension run copy "input & mesh.vtk" "new mesh.vtk")
file(WRITE "${repo}/input & mesh.vtk" "other data\n")
check(1 "${VV}" extension run copy "input & mesh.vtk" "new mesh.vtk")
check(1 "${VV}" extension run copy "input & mesh.vtk" bad.vtk)
if(EXISTS "${repo}/bad.vtk")
  message(FATAL_ERROR "Invalid output reached the destination")
endif()
file(READ "${repo}/new mesh.vtk" result)
if(NOT result STREQUAL mesh)
  message(FATAL_ERROR "Unexpected extension output: ${result}")
endif()

# The same scalar name is independent on points and cells.
file(WRITE "${repo}/fields.vtk" "${mesh}" [[POINT_DATA 3
SCALARS regions int
LOOKUP_TABLE default
1 2 3
SCALARS regions-2 int
LOOKUP_TABLE default
4 5 6
]])
file(WRITE "${repo}/label/label.cmake" [=[
file(READ "${CMAKE_ARGV4}" mesh)
set(name "$ENV{VV_SCALAR_NAME}")
if(CMAKE_ARGV3 STREQUAL "cell")
  string(APPEND mesh "CELL_DATA 1\nSCALARS ${name} int\nLOOKUP_TABLE default\n8\n")
elseif(name STREQUAL "regions")
  string(REPLACE "1 2 3" "7 8 9" mesh "${mesh}")
else()
  string(APPEND mesh "SCALARS ${name} int\nLOOKUP_TABLE default\n7 8 9\n")
endif()
file(WRITE "${CMAKE_ARGV5}" "${mesh}")
]=])
function(label association expected)
  file(WRITE "${repo}/label/vv-extension.json"
    "{\"name\":\"label\",\"${association}Scalar\":\"regions\",\"command\":[\"${CMAKE_COMMAND}\",\"-P\",\"label.cmake\",\"${association}\"]}")
  set(path "${repo}/${association}${ARGN}.vtk")
  check(0 "${VV}" extension run ${ARGN} ./label fields.vtk "${path}")
  file(READ "${path}" result)
  if(NOT result MATCHES "${expected}")
    message(FATAL_ERROR "Wrong ${association} scalar output: ${result}")
  endif()
endfunction()
label(cell "CELL_DATA 1\nSCALARS regions int")
label(point "1 2 3.*SCALARS regions-3 int")
label(point "SCALARS regions int\nLOOKUP_TABLE default\n7 8 9" --overwrite-scalar)
file(WRITE "${repo}/label/label.cmake" [[configure_file("${CMAKE_ARGV4}" "${CMAKE_ARGV5}" COPYONLY)]])
check(1 "${VV}" extension run ./label fields.vtk ignored-name.vtk)

# Readers receive the original file. vv converts recognized inputs for transforms.
file(MAKE_DIRECTORY "${repo}/vendor tool/data")
file(WRITE "${repo}/vendor tool/vv-extension.json"
  "{\"name\":\"vendor\",\"reads\":[\".mesh\",\".json\"],\"command\":[\"${CMAKE_COMMAND}\",\"-P\",\"read.cmake\"]}")
file(WRITE "${repo}/vendor tool/data/triangle.vtk" "${mesh}")
file(WRITE "${repo}/vendor tool/read.cmake" [=[
file(READ "${CMAKE_ARGV3}" raw)
if(NOT raw STREQUAL "private format")
  message(FATAL_ERROR "Reader invoked on the wrong input")
endif()
configure_file(data/triangle.vtk "${CMAKE_ARGV4}" COPYONLY)
]=])
check(0 "${VV}" extension install "./vendor tool")
# A CLI tool can read an unknown format itself, but cannot bypass a failed reader.
file(WRITE "${repo}/vendor tool/vv-extension.json"
  "{\"name\":\"raw\",\"command\":[\"${CMAKE_COMMAND}\",\"-P\",\"read.cmake\"]}")
check(0 "${VV}" extension install "./vendor tool")
file(REMOVE_RECURSE "${repo}/vendor tool")
file(WRITE "${repo}/case.private" "private format")
check(0 "${VV}" extension run raw case.private raw.vtk)
file(WRITE "${repo}/case.MESH" "private format")
file(WRITE "${repo}/surface.json" [[{"vertices":[0,0,0,1,0,0,0,1,0],"indices":[0,1,2]}]])
check(0 "${VV}" extension run vendor case.MESH direct.vtk)
check(0 "${VV}" extension run copy case.MESH transformed.vtk)
check(0 "${VV}" extension run copy surface.json from-json.vtk)
# A missing second input stops before GUI startup only if the first load succeeded.
check(1 "${VV}" case.MESH missing.vtk)
file(WRITE "${repo}/broken.mesh" "invalid")
check(3 "${VV}" broken.mesh)
check(1 "${VV}" extension run copy broken.mesh forbidden.vtk)
if(EXISTS "${repo}/forbidden.vtk")
  message(FATAL_ERROR "Failed reader published output")
endif()
file(MAKE_DIRECTORY "${repo}/conflict")
file(WRITE "${repo}/conflict/vv-extension.json"
  [[{"name":"conflict","reads":[".mesh"],"command":["unused"]}]])
check(0 "${VV}" extension install conflict)
check(3 "${VV}" case.MESH missing.vtk)
check(1 "${VV}" extension run raw case.MESH ambiguous.vtk)
check(0 "${VV}" extension run vendor case.MESH explicit.vtk)
check(0 "${VV}" extension remove conflict)
check(1 "${VV}" case.MESH missing.vtk)
check(0 "${VV}" extension remove vendor)
check(2 "${VV}" case.MESH missing.vtk)

check(0 "${VV}" extension remove copy)
check(1 "${VV}" extension remove copy)
check(1 "${VV}" extension run copy "input & mesh.vtk" removed.vtk)
if(EXISTS "${root}/installed/copy" OR NOT EXISTS "${repo}/uncommitted copy/local-only")
  message(FATAL_ERROR "Removal must delete only the installed copy")
endif()
check(0 "${VV}" extension install "./uncommitted copy")

if(UNIX)
  # Isolate PATH so a regression cannot launch a real agent.
  set(ENV{PATH} "${root}")
  check(1 "${VV}" extension build)
  check(0 "${VV}" extension build --help)
  file(WRITE "${root}/codex" [=[#!/bin/sh
test "$#" = 1 || exit 2
case "$1" in
  *vv-extension.json*output.vtk*) ;;
  *) exit 3 ;;
esac
test -x "$VV_EXECUTABLE" && test -f "input & mesh.vtk" || exit 4
read -r line && echo "$line" && exit 23
exit 5
]=])
  check(0 /bin/chmod +x "${root}/codex")
  execute_process(COMMAND "${VV}" extension build WORKING_DIRECTORY "${repo}"
    INPUT_FILE "${repo}/input & mesh.vtk" RESULT_VARIABLE result OUTPUT_VARIABLE stdout TIMEOUT 5)
  if(NOT result STREQUAL "23" OR NOT stdout MATCHES "other data")
    message(FATAL_ERROR "Agent session failed: ${result} ${stdout}")
  endif()
  check(1 "${VV}" extension build claude)
endif()
file(REMOVE_RECURSE "${root}")
