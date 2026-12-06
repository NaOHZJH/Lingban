"""情绪标记解析与规则分类测试。"""

import unittest

from ai_service.llm.emotion import classify_emotion, parse_emotion_marker
from ai_service.protocol.models import Emotion


class ParseEmotionMarkerTest(unittest.TestCase):
    def test_valid_marker_at_end(self) -> None:
        clean, emotion = parse_emotion_marker("今天好开心\n[emotion:happy]")
        self.assertEqual(clean, "今天好开心")
        self.assertEqual(emotion, Emotion.HAPPY)

    def test_marker_with_surrounding_whitespace(self) -> None:
        clean, emotion = parse_emotion_marker("回复内容\n\n[emotion:  curious  ]  \n")
        self.assertEqual(clean, "回复内容")
        self.assertEqual(emotion, Emotion.CURIOUS)

    def test_no_marker(self) -> None:
        text = "就是普通回复"
        clean, emotion = parse_emotion_marker(text)
        self.assertEqual(clean, text)
        self.assertIsNone(emotion)

    def test_invalid_value_kept(self) -> None:
        text = "回复[emotion:angry]"
        clean, emotion = parse_emotion_marker(text)
        self.assertEqual(clean, text)
        self.assertIsNone(emotion)

    def test_marker_not_at_end_kept(self) -> None:
        text = "[emotion:happy] 开头的标记"
        clean, emotion = parse_emotion_marker(text)
        self.assertEqual(clean, text)
        self.assertIsNone(emotion)

    def test_marker_only(self) -> None:
        clean, emotion = parse_emotion_marker("[emotion:sad]")
        self.assertEqual(clean, "")
        self.assertEqual(emotion, Emotion.SAD)

    def test_empty_text(self) -> None:
        clean, emotion = parse_emotion_marker("")
        self.assertEqual(clean, "")
        self.assertIsNone(emotion)


class ClassifyEmotionTest(unittest.TestCase):
    def test_happy(self) -> None:
        self.assertEqual(classify_emotion("我今天太开心了"), Emotion.HAPPY)

    def test_sad(self) -> None:
        self.assertEqual(classify_emotion("有点难过"), Emotion.SAD)

    def test_curious(self) -> None:
        self.assertEqual(classify_emotion("这是为什么？"), Emotion.CURIOUS)

    def test_neutral(self) -> None:
        self.assertEqual(classify_emotion("你好"), Emotion.NEUTRAL)


if __name__ == "__main__":
    unittest.main()
