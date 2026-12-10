#!/bin/bash
# Tum offline birim testlerini derler ve kosar. Kullanim: bash tests/run_all.sh [hedef...]
# Ciktilar build/verify/ altina (git disi) yazilir.
cd "$(dirname "$0")/.." || exit 1
mkdir -p build/verify
export PATH="/c/projeler/toolchains/mingw32/bin:$PATH"
F="-std=c++17 -Os -static -D_WIN32_WINNT=0x0501 -DWINVER=0x0501 -finput-charset=UTF-8 -fexec-charset=UTF-8 -Ithird_party/cjson -Isrc -Wall -Wextra"
O="build/verify/cJSON.o build/verify/xp_compat.o"
L="-luser32 -ladvapi32 -lshell32"
want="$*"
G="-Os -D_WIN32_WINNT=0x0501 -DWINVER=0x0501"
[ -f build/verify/cJSON.o ] || i686-w64-mingw32-gcc $G -Ithird_party/cjson -c third_party/cjson/cJSON.c -o build/verify/cJSON.o || exit 1
[ -f build/verify/xp_compat.o ] || i686-w64-mingw32-gcc $G -Isrc -c src/platform/xp_compat.c -o build/verify/xp_compat.o || exit 1
b() {
  n=$1; shift
  if [ -n "$want" ] && ! echo " $want " | grep -q " $n "; then return; fi
  if ! i686-w64-mingw32-g++ $F -o build/verify/$n.exe "$@" $O $L > build/verify/$n.build.log 2>&1; then
    echo "$n: DERLEME HATASI"; grep -m3 error build/verify/$n.build.log; return
  fi
  grep -q "warning" build/verify/$n.build.log && echo "$n: uyari var"
  echo "$n: $(timeout 300 ./build/verify/$n.exe 2>&1 | tail -1)"
}
b t_sse tests/test_sse.cpp src/core/sse.cpp src/core/stream_accum.cpp
b t_wanth tests/test_wire_anthropic.cpp src/core/wire_anthropic.cpp src/core/stream_accum.cpp src/core/sse.cpp
b t_wresp tests/test_wire_responses.cpp src/core/wire_responses.cpp src/core/sse.cpp src/core/stream_accum.cpp
b t_appr tests/test_approval.cpp src/core/i18n.cpp src/core/approval.cpp
b t_term -DRASAT_PROC_TEST -DRASAT_TERMINAL_TEST tests/test_terminal.cpp src/tools/terminal_tool.cpp src/platform/proc_win32.cpp
b t_files tests/test_files.cpp src/core/i18n.cpp src/tools/file_tools.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_text tests/test_text.cpp src/core/text.cpp src/core/chat.cpp src/platform/winenv.cpp
b t_models tests/test_model_list.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/model_list.cpp src/core/provider.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/config.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_provider tests/test_provider.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/provider.cpp src/core/config.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_conf tests/test_config.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_envw tests/test_env_write.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_ui tests/test_ui_bridge.cpp src/gui/ui_bridge.cpp
b t_composer tests/test_composer.cpp
b t_layoutw tests/test_layout_widths.cpp
b t_attachread tests/test_attach_read.cpp src/core/i18n.cpp src/core/text.cpp src/gui/attach_read.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_gui_model tests/test_gui_model.cpp src/core/i18n.cpp src/gui/transcript_model.cpp src/gui/theme.cpp src/core/text.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp -lgdi32
b t_view tests/test_transcript_view.cpp src/core/i18n.cpp src/gui/transcript_view.cpp src/gui/transcript_model.cpp src/gui/theme.cpp src/gui/ui_bridge.cpp src/core/text.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp -lgdi32
b t_http tests/test_http.cpp src/core/http.cpp src/core/text.cpp src/platform/winenv.cpp
b t_loop tests/test_agent_loop.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/provider.cpp src/core/config.cpp src/core/yaml_min.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/agent_loop.cpp src/tools/registry.cpp src/tools/memory_tool.cpp src/core/memory_store.cpp src/tools/skills_tools.cpp src/core/skills.cpp src/core/prune.cpp src/core/retry.cpp src/core/sse.cpp src/core/stream_accum.cpp src/core/approval.cpp src/core/chat.cpp src/core/text.cpp src/tools/terminal_tool.cpp src/tools/file_tools.cpp src/platform/proc_win32.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_mem tests/test_memory.cpp src/core/i18n.cpp src/core/memory_store.cpp src/tools/memory_tool.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp src/core/text.cpp
b t_mono tests/test_mem_monotonic.cpp src/core/memory_store.cpp src/core/text.cpp src/platform/winenv.cpp
b t_skills tests/test_skills.cpp src/core/i18n.cpp src/core/skills.cpp src/tools/skills_tools.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp src/core/text.cpp
b t_skbundle tests/test_skills_bundle.cpp src/core/i18n.cpp src/app/skills_bundle.cpp src/core/skills.cpp src/core/text.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_sess tests/test_session.cpp src/core/i18n.cpp src/core/redact.cpp src/core/text.cpp src/core/session_log.cpp src/platform/session_file.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_redact tests/test_redact.cpp tests/corpus/redact_corpus.cpp src/core/redact.cpp
b t_prune tests/test_prune.cpp src/core/prune.cpp
b t_retry tests/test_retry.cpp src/core/i18n.cpp src/core/retry.cpp
b t_reason tests/test_reasoning.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_yaml tests/test_yaml_prompt.cpp src/core/i18n.cpp src/core/yaml_min.cpp src/core/prompt_builder.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp
b t_ca tests/test_ca_pem.cpp src/platform/os_lang.cpp src/core/i18n.cpp src/core/reasoning.cpp src/app/app_common.cpp src/app/skills_bundle.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/core/chat.cpp src/core/memory_store.cpp src/tools/memory_tool.cpp src/core/skills.cpp src/tools/skills_tools.cpp src/core/prompt_builder.cpp src/core/session_log.cpp src/platform/session_file.cpp src/core/redact.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp src/core/sse.cpp
b t_home tests/test_home.cpp src/platform/os_lang.cpp src/core/i18n.cpp src/core/reasoning.cpp src/app/app_common.cpp src/app/skills_bundle.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/core/chat.cpp src/core/memory_store.cpp src/tools/memory_tool.cpp src/core/skills.cpp src/tools/skills_tools.cpp src/core/prompt_builder.cpp src/core/session_log.cpp src/platform/session_file.cpp src/core/redact.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp src/core/sse.cpp
b t_fsread tests/test_fs_read_checked.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/text.cpp src/platform/winenv.cpp src/platform/fs_win32.cpp src/core/sse.cpp
b t_sarch tests/test_session_archive.cpp src/platform/os_lang.cpp src/core/i18n.cpp src/core/reasoning.cpp src/app/session_archive.cpp src/app/app_common.cpp src/app/skills_bundle.cpp src/core/agent_loop.cpp src/tools/registry.cpp src/tools/memory_tool.cpp src/core/memory_store.cpp src/tools/skills_tools.cpp src/core/skills.cpp src/core/prune.cpp src/core/retry.cpp src/core/sse.cpp src/core/stream_accum.cpp src/core/approval.cpp src/core/chat.cpp src/core/config.cpp src/core/provider.cpp src/core/model_list.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/core/yaml_min.cpp src/core/prompt_builder.cpp src/core/redact.cpp src/core/text.cpp src/core/session_log.cpp src/platform/session_file.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp src/tools/terminal_tool.cpp src/tools/file_tools.cpp src/platform/proc_win32.cpp
b t_slash tests/test_slash.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/provider.cpp src/core/config.cpp src/core/yaml_min.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/app/slash.cpp src/core/agent_loop.cpp src/tools/registry.cpp src/tools/memory_tool.cpp src/core/memory_store.cpp src/tools/skills_tools.cpp src/core/skills.cpp src/core/prune.cpp src/core/retry.cpp src/core/sse.cpp src/core/stream_accum.cpp src/core/approval.cpp src/core/chat.cpp src/core/redact.cpp src/core/text.cpp src/tools/terminal_tool.cpp src/tools/file_tools.cpp src/platform/proc_win32.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
b t_i18n tests/test_i18n.cpp src/platform/os_lang.cpp src/platform/net_text.cpp src/app/skills_bundle.cpp src/gui/transcript_model.cpp src/core/i18n.cpp src/core/reasoning.cpp src/core/provider.cpp src/core/config.cpp src/core/yaml_min.cpp src/core/wire_common.cpp src/core/wire_anthropic.cpp src/core/wire_responses.cpp src/app/slash.cpp src/core/agent_loop.cpp src/tools/registry.cpp src/tools/memory_tool.cpp src/core/memory_store.cpp src/tools/skills_tools.cpp src/core/skills.cpp src/core/prune.cpp src/core/retry.cpp src/core/sse.cpp src/core/stream_accum.cpp src/core/approval.cpp src/core/chat.cpp src/core/redact.cpp src/core/text.cpp src/tools/terminal_tool.cpp src/tools/file_tools.cpp src/platform/proc_win32.cpp src/platform/fs_win32.cpp src/platform/winenv.cpp
if [ -z "$want" ] || echo " $want " | grep -q " t_version "; then
  if bash tests/test_version.sh > build/verify/t_version.log 2>&1; then
    echo "t_version: $(tail -1 build/verify/t_version.log)"
  else
    echo "t_version: BASARISIZ"
    tail -5 build/verify/t_version.log
  fi
fi
