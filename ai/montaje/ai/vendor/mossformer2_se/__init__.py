"""MossFormer2 speech enhancement network (48 kHz), from ClearerVoice-Studio by Alibaba's Speech Lab.

Copyright (c) Alibaba, Inc. and its affiliates. Licensed under the Apache License, Version 2.0:
https://www.apache.org/licenses/LICENSE-2.0 . Source: https://github.com/modelscope/ClearerVoice-Studio
(package clearvoice 0.1.2, clearvoice/models/mossformer2_se). Changes: the unused torchinfo import was removed.
The clearvoice package itself isn't installed because it pins numpy<2, librosa, opencv and soundfile versions
that clash with ComfyUI's."""
