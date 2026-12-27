"""Adaptive v1. The native build translates this pure function to C++."""

from math import floor


def schedule(stability, difficulty, grade, recall, latency, count, daily, allowance):
    old = min(max(stability, 600.0 / 86400.0), 3650.0)
    d = min(max(difficulty, 0.0), 1.0)
    r = min(max(recall, 0.0), 1.0)
    budget = min(max(allowance, 1.0), 180.0)
    speed = max(0.7, budget / max(budget, min(latency, 3600.0)))
    if grade == 0:
        multiplier = 0.25
        adjusted = d + 0.16
    elif grade == 1:
        multiplier = 0.65 + r * 0.45
        adjusted = d + 0.07 - r * 0.06
    elif grade == 2:
        multiplier = 1.05 + r * 0.3
        adjusted = d + 0.03 - r * 0.04
    elif grade == 3:
        multiplier = 1.35 + r * 0.55
        adjusted = d - 0.035 - r * 0.035
    else:
        multiplier = 1.7 + r * 0.8
        adjusted = d - 0.07 - r * 0.05
    new_difficulty = min(max(adjusted, 0.0), 1.0)
    if daily:
        scaled = old * multiplier
        if grade != 0:
            scaled = scaled * speed * (1.15 - 0.3 * d)
        days = min(max(scaled, 1.0), 3650.0)
        return days, new_difficulty, floor(days) * 86400, True
    if count == 0 or grade == 0:
        seconds = 600
    elif old <= 600.0 / 86400.0:
        seconds = 3600 if grade >= 3 else 600
    elif old <= 3600.0 / 86400.0:
        seconds = 28800 if grade >= 3 else 3600
    elif old <= 28800.0 / 86400.0:
        seconds = 86400 if grade >= 3 else 28800
    else:
        seconds = 86400
    return seconds / 86400.0, new_difficulty, seconds, seconds >= 86400
