#!/usr/bin/env bash
# install.sh — установка Whisper-диктовки (Arch Linux, KDE/Plasma, Wayland)
# Перечень файлов набора: whisper-dictate, whisper-npu-env, beep_*.wav, README.md
set -euo pipefail

SCRIPT_NAME="whisper-dictate"
BEEPS="beep_start.wav beep_stop.wav beep_err.wav"
MODEL_URL="https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q8_0.bin"
MODEL_FILE="$HOME/.local/share/whisper/models/ggml-large-v3-turbo-q8_0.bin"
MODEL_SIZE_EXPECTED=874188075
VAD_URL="https://huggingface.co/ggml-org/whisper-vad/resolve/9ffd54a1e1ee413ddf265af9913beaf518d1639b/ggml-silero-v6.2.0.bin"
VAD_FILE="$HOME/.local/share/whisper/models/ggml-silero-v6.2.0.bin"
VAD_SHA256="2aa269b785eeb53a82983a20501ddf7c1d9c48e33ab63a41391ac6c9f7fb6987"
daemon_installed=false

check_vad_sha() {
    local file="$1"
    (cd "$(dirname "$file")" && printf '%s  %s\n' "$VAD_SHA256" "$(basename "$file")" | sha256sum -c --status)
}

cd "$(dirname "$0")"   # работаем из директории набора

pkg_list="whisper-cpp ggml-cpu ggml-vulkan wl-clipboard"

echo "==> 1/6 Пакеты из официальных репо Arch (потребуется sudo)"
echo "    устанавливаются в систему (см. /usr/bin, /usr/lib):"
for p in $pkg_list; do
    echo "      [$p]"
done
sudo pacman -S --needed $pkg_list

echo
echo "==> 2/6 Директории пользователя"
mkdir -p "$HOME/.local/bin" "$HOME/.local/share/whisper/models" "$HOME/.local/share/whisper/tmp" "$HOME/.config/autostart"
echo "      создано:  $HOME/.local/bin"
echo "                $HOME/.local/share/whisper/models"
echo "                $HOME/.local/share/whisper/tmp"

echo
echo "==> 3/6 Скрипт и звуки"
install -m 755 "$SCRIPT_NAME" "$HOME/.local/bin/$SCRIPT_NAME"
echo "      $PWD/$SCRIPT_NAME  ->  $HOME/.local/bin/$SCRIPT_NAME"
for b in $BEEPS; do
    install -m 644 "$b" "$HOME/.local/share/whisper/$b"
    echo "      $PWD/$b  ->  $HOME/.local/share/whisper/$b"
done

echo
echo "==> 4/6 Демон горячей клавиши"
if [ -x "../src/build/whisper-hotkeyd" ]; then
    install -m 755 "../src/build/whisper-hotkeyd" "$HOME/.local/bin/whisper-hotkeyd"
    sed "s|^Exec=.*|Exec=$HOME/.local/bin/whisper-hotkeyd|" \
        "../src/whisper-hotkeyd.desktop" > "$HOME/.config/autostart/whisper-hotkeyd.desktop"
    if [ -x "../src/build/whisper-npu-native" ]; then
        install -m 755 "../src/build/whisper-npu-native" "$HOME/.local/bin/whisper-npu-native"
    fi
    daemon_installed=true
    echo "      демон и автозапуск установлены"
else
    echo "      сборка демона не найдена, пропускаю"
fi

echo
echo "==> 5/6 Модель ($(( MODEL_SIZE_EXPECTED / 1024 / 1024 )) МБ)"
echo "      ->  $MODEL_FILE"
if [ -s "$MODEL_FILE" ] && [ "$(stat -c%s "$MODEL_FILE")" -eq "$MODEL_SIZE_EXPECTED" ]; then
    echo "    уже скачана, пропускаю."
else
    curl -L --fail --progress-bar -o "$MODEL_FILE" "$MODEL_URL"
    [ "$(stat -c%s "$MODEL_FILE")" -eq "$MODEL_SIZE_EXPECTED" ] || { echo "    ОШИБКА: размер файла не совпал"; rm -f "$MODEL_FILE"; exit 1; }
fi

echo
echo "==> 6/6 Модель обработки пауз Silero VAD 6.2.0"
echo "      ->  $VAD_FILE"
if [ -f "$VAD_FILE" ] && check_vad_sha "$VAD_FILE"; then
    echo "    уже установлена и проверена, пропускаю."
else
    vad_tmp=$(mktemp "$VAD_FILE.tmp.XXXXXX")
    if ! curl -L --fail --progress-bar -o "$vad_tmp" "$VAD_URL"; then
        rm -f "$vad_tmp"
        echo "    ОШИБКА: не удалось скачать модель VAD" >&2
        exit 1
    fi
    if ! check_vad_sha "$vad_tmp"; then
        rm -f "$vad_tmp"
        echo "    ОШИБКА: SHA-256 модели VAD не совпал" >&2
        exit 1
    fi
    mv -f "$vad_tmp" "$VAD_FILE"
    echo "    модель скачана и проверена."
fi

echo
echo "==> Дополнительно: Intel NPU (необязательно)"
install -m 755 whisper-npu-native-env "$HOME/.local/bin/whisper-npu-env"
echo "      $PWD/whisper-npu-native-env  ->  $HOME/.local/bin/whisper-npu-env"
NPU_ENV="$HOME/.local/share/whisper/npu-native"
read -r -p "    Подготовить автономное окружение NPU (C++ OpenVINO, без Python, около 320 МБ)? [y/N] " npu_ans
if [ "${npu_ans:-n}" = "y" ] || [ "${npu_ans:-n}" = "Y" ]; then
    "$HOME/.local/bin/whisper-npu-env" install --env "$NPU_ENV"
    echo "    Модель OpenVINO для NPU можно скачать позже: whisper-npu-env model"
else
    echo "    пропущено. Позже: whisper-npu-env install   (и whisper-npu-env model)"
fi

if [ "$daemon_installed" = true ]; then
    running_pid=$(ps -eo pid=,args= | awk -v bin="$HOME/.local/bin/whisper-hotkeyd" '$2 == bin && $3 != "--recognizer-worker" { print $1; exit }')
    if [ -z "$running_pid" ]; then
        setsid -f "$HOME/.local/bin/whisper-hotkeyd" \
            </dev/null >>"$HOME/.local/share/whisper/tmp/daemon.log" 2>&1
        echo "      демон запущен в текущей сессии"
    else
        echo "      демон уже запущен (PID $running_pid); перезапусти его, чтобы применить обновление"
    fi
fi

echo
echo "Готово. Проверка:"
echo "  1-й запуск:  $HOME/.local/bin/$SCRIPT_NAME   (бип — говори)"
echo "  2-й запуск:  $HOME/.local/bin/$SCRIPT_NAME   (бип — идет распознавание)"
echo "  Результат — в буфере обмена (Ctrl+V) и в уведомлении KDE."
echo "  Подробно: README.md"
