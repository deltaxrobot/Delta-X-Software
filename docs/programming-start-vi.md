# Bắt đầu lập trình trên Delta X

## Chạy thử khi chưa nối robot

Trong **Program**, chọn một worker đang rảnh rồi nhấn **New**. Chương trình
sau chỉ cộng số và ghi biến của dự án; nó không cần camera hay robot:

```gcode
#Learn.Total = 0
FOR #Learn.i = 1 TO 3
    #Learn.Total = #Learn.Total + #Learn.i
ENDFOR
assert(#Learn.Total == 6, "Unexpected sum")
logMessage("PASS: total is 6")
```

Chọn **More → Validate syntax**, sau đó **Run**. Mở **Inspect → Watch**:
`Learn.Total` phải bằng 6. Thử sửa `TO 3` thành `TO 4`: tổng thành 10,
nên `assert` báo lỗi. Xem dòng lỗi và trạng thái trong **Inspect**. Kiểm tra
cú pháp không xác nhận đường đi, vùng làm việc hay tình trạng thiết bị.

## Từ điểm trong khay đến tọa độ robot

1. Trong **Geometry → Points**, tạo danh sách `PickPositions`. Nhập X/Y
   trong **hệ khay**; phần tử đầu tiên có chỉ số 0. Đừng lấy tọa độ XY robot
   rồi coi là tọa độ khay. Chỉ dùng Z đã lưu cho chuyển động nếu nó thực sự
   là Z đã dạy trong hệ robot.
2. Trong **Geometry → Transforms**, tạo `TrayToRobot` với hệ nguồn là khay,
   hệ đích là robot, đầu ra mm. Kiểm tra bằng một mốc độc lập trước khi lưu.
   Xem [bộ số mẫu và dung sai](point-tool-calibration.md).
3. Đọc [chương trình mẫu đầy đủ](../script-example/robot-workshop/05-tray-to-robot-preview.gcode).
   Khi đưa vào Program và chạy nguyên bản, nó chỉ tính XY. Với bộ mốc mẫu,
   điểm khay (5, 6) phải ra điểm robot (94, 205). Xem `Learn.RobotXY` trong
   **Watch**, so với tọa độ đo thực tế. Biến đổi phẳng không tính Z.
4. Chỉ sau khi đã xác nhận gốc, chế độ tuyệt đối, Z, tốc độ, khoảng hở và
   **toàn bộ đường đi** mới xem xét các dòng chuyển động đang được chú thích.
   Nếu cần nâng, đi ngang rồi hạ, lập trình từng chặng; một lệnh G01 không tự tránh khay.

## Tra cứu theo câu hỏi

| Tôi muốn… | Mở mục |
| --- | --- |
| Lặp N lần, lặp theo điều kiện, rẽ nhánh, viết hàm | [Ví dụ ngôn ngữ](../script-example/gscript-command-tour/00-language.gcode) |
| Biết lệnh cần tham số nào hoặc plugin thêm lệnh gì | [Chữ ký lệnh của bản đang dùng](command-signatures.md) và [tác dụng từng nhóm](programming-commands.md) |
| Tính góc, khoảng cách, biến đổi tọa độ | [Ví dụ toán học](../script-example/gscript-command-tour/01-math.gcode) và [điểm, ma trận](../script-example/gscript-command-tour/03-points-and-map.gcode) |
| Chỉnh biến lúc chạy, xem lỗi, dừng worker | [Editor, Watch và runtime](gscript-runtime.md) |
| Biết G-code nào đúng với robot, băng tải hoặc slider | [Tra theo thiết bị và firmware](programming-gcode.md) |
| Nhận dạng vật, lấy quyền gắp, phối hợp nhiều robot | [Vision](detector-tools.md) và [ví dụ phân loại](multi-robot-conveyor-sorting.md) |
| Kiểm tra trước khi chạy thật | [Checklist vận hành](gscript-acceptance-checklist.md) |

Gõ từ khóa như `ENDFOR`, `TrayToRobot`, `M317` hoặc `claimObject` vào
ô tìm trong Help. Chọn tài liệu khớp; nhấn Enter để tới kết quả kế tiếp
trên trang đó. Mở ví dụ trong Help **không** chạy ví dụ.
