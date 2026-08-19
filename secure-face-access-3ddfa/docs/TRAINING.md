# Training and Calibration

## Initial deployment

No Kaggle training is required. Use pretrained RetinaFace, HeadPose, MiniFASNet, and ArcFace (UniFace), then enroll local users. The employee database contains encrypted templates only and is not a neural-network training dataset.

## Required calibration protocol

1. Obtain informed consent and define retention/deletion rules.
2. Use the real camera, lens, resolution, distance, and lighting.
3. Separate enrollment, genuine-query, and impostor-query recordings.
4. Do not evaluate on frames taken from the same short burst as enrollment.
5. Sweep cosine thresholds and ambiguity margins.
6. Report false accept rate, false reject rate, true accept rate, and latency percentiles.
7. Repeat by relevant environmental and demographic groups to detect performance gaps.
8. Freeze the chosen model hash, threshold, config, and report version.

## When training may be justified

- A measured domain shift cannot be solved with camera placement, exposure, quality gates, or calibration.
- A chosen PAD architecture performs poorly on local attack media.
- You possess a legally usable dataset and can maintain identity-disjoint train/validation/test splits.

Do not train a closed-set classifier whose output classes are current employees; staff changes should be handled through enrollment/revocation, not model retraining.
