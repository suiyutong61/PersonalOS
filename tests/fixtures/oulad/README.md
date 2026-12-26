# OULAD fixture (100 students, AAA 2013J, 6 assessments)

This directory contains a deterministic subset of the **Open University Learning
Analytics Dataset (OULAD)** used only by `tst_ai_planning` to exercise
data-driven progress projection.

## Source and license

- Dataset: Open University Learning Analytics Dataset (OULAD)
- Official repository page: https://archive.ics.uci.edu/dataset/349/open+university+learning+analytics+dataset
- DOI: https://doi.org/10.24432/C5KK69
- License: **Creative Commons Attribution 4.0 International (CC BY 4.0)**
  https://creativecommons.org/licenses/by/4.0/
- Citation: Kuzilek, J., Hlosta, M., & Zdrahal, Z. (2015). *Open University
  Learning Analytics dataset*. UCI Machine Learning Repository.

## Exact selection

- Full official archive SHA-256:
  `F2ED1902616C1FE8D2824D872C0B7D2D72BE435BF0124D077044FE4BE2C6D3E4`
- Module/presentation: `AAA` / `2013J`.
- `assessments.csv`: all 6 assessments for that presentation.
- `studentAssessment.csv`: 100 students with at least 4 submitted scores,
  intentionally composed of the 20 lowest-scoring eligible students plus 80
  other eligible students. 494 rows, 5 assessment IDs; the exam `1757` is
  absent for all selected students, preserving a real "not submitted → unknown"
  case. 24 rows are below the pass threshold of 40.
- `studentInfo.csv`: those 100 students from the same module/presentation.
- `studentVle.csv` is intentionally omitted: click counts are not study minutes,
  so the test must not turn clicks into `actual_minutes`.

## Reproduction

The subset can be regenerated from the official archive with a CSV filter:
module `AAA`, presentation `2013J`, and the student IDs listed in
`studentInfo.csv`. No values were altered.

## What this fixture does and does not prove

It provides real assessment weights, scores, missing submissions and student
identifiers for deterministic projection/adoption tests. It does **not**
provide natural-language progress reports, so it cannot validate the quality of
AI interpretation; the test supplies a deterministic interpretation derived
from the score rows and labels that boundary explicitly.
