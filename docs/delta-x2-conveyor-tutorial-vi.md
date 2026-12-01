# Delta X 2 gắp vật trên băng tải và đặt cùng hướng

Một chiếc thìa đi qua camera, rồi mới đến tay robot. Camera nhìn thấy **tâm và hướng của thìa**. Trong lúc thìa đi ra khỏi ảnh, phần mềm dùng **tốc độ băng tải** để tính xem tâm thìa đã đến đâu. Robot xoay đầu hút theo thìa, gắp lên rồi xoay về hướng đã dạy ở khay.

## Muốn xem robot chạy trước?

1. Trong **Operate**, bấm **Run 3D simulation**. Nếu đã có cell, mở nút này trong **Examples**.
2. Mô phỏng tự chạy. Nhìn mũi tên ở ô camera, rồi nhìn đầu hút xoay khi robot đón vật.
3. Sau khi robot nhả vật, nhìn dòng dưới cùng. **Placed** là số vật đã đặt. **W** là góc trục xoay của robot. **Part** là hướng của vật sau khi đặt. Trong ví dụ này, mục tiêu là **Part gần 90°**.
4. Bấm **Stop after pick** để robot đặt xong vật đang gắp rồi dừng chương trình.

![Màn hình sau một lần đặt. Đọc số vật ở Placed và góc của vật ở Part.](assets/oriented-conveyor/placed.png)

Ví dụ trên đã được hiệu chuẩn sẵn. Khi lắp một dây chuyền mới, hãy làm lần lượt các bước dưới đây. Các số trên ảnh là số của mô phỏng.

## 1. Lắp thiết bị và đánh dấu chiều chạy

Đặt camera ở đầu vào, robot ở phía sau theo chiều vật chạy. Đặt khay trong tầm với của robot. Chỉnh ánh sáng và nét đến khi thấy trọn vật, sau đó cố định camera. Băng tải có thể nằm chéo so với robot.

![Bố trí mẫu. Camera ở bên trái, vùng gắp dưới robot, khay ở bên cạnh băng tải.](assets/oriented-conveyor/install.png)

**Dừng băng tải.** Chọn một mốc cố định trên khung băng tải làm gốc đo. Đánh dấu **+X dọc chiều chạy**, **+Y ngang băng tải**. Lấy mặt trên của vật, nơi đầu hút chạm vào, làm cao độ **Z = 0** của băng tải. Dùng cùng gốc và chiều này khi đo ở cả hai vùng trong hình.

![Nhìn từ trên xuống. Vùng camera và vùng robot dùng cùng gốc đo. Chấm tròn để dạy, dấu chéo để kiểm tra.](assets/oriented-conveyor/reference-marks-vi.png)

## 2. Kiểm tra xem camera có phân biệt được hai đầu vật

1. Trong **Operate**, bấm **Set up my robot** (hoặc **New cell** nếu đã có cell). Ở **Devices**, chọn **Delta X 2** và kết nối. Khi vùng chuyển động đã trống, cho robot về **Home**. Jog một đoạn ngắn rồi đọc **Position** để kiểm tra tọa độ.
2. Trong **Devices → Encoder**, chọn **Virtual Encoder** cho nguồn theo dõi số 0. Đây là nơi phần mềm dùng tốc độ đo được ở bước 6 để ước tính quãng đường của vật.
3. Vào **Devices → Cameras → Open webcam**, chọn đúng webcam USB và bấm **Start selected**. Đặt một vật lên băng tải đang dừng. Trong **Setup**, chốt độ phân giải, vùng cắt và hiệu chỉnh ống kính trước khi đo tọa độ.
4. Bật **Blob**, **Angle** và theo dõi vật. Với vật có một đầu rộng, chọn **Angle direction → Wide end**. Dùng **Blob mask** chỉnh ngưỡng để tách vật khỏi nền, rồi trở lại **Overlay**.

**Thử ngay:** quay vật nửa vòng. Nếu mũi tên vẫn chỉ vào cùng đầu rộng của vật, camera đã phân biệt được hai đầu. Nếu hai đầu giống hệt nhau, cần một dấu hoặc đặc điểm để camera nhận ra hướng.

![Ví dụ nhận diện. Số cạnh khung là mã vật, dấu cộng là điểm hút, mũi tên là hướng đầu rộng.](assets/oriented-conveyor/detector-vi.png)

## 3. Khai báo điểm gắp, điểm đặt và đầu hút

Từ sơ đồ 3D, bấm **Set up picking…**. Khi dùng robot thật, mở **Program → Create… → Conveyor pick and place…**. Với cấu hình mới, phần mềm đã chọn một robot bốn trục, camera đầu vào và một chu kỳ ở chế độ xem trước. Nếu mở lại cấu hình đã lưu, kiểm tra các lựa chọn trong **Workers**.

- Trong **Workers**, giữ một dòng cho robot 0, chọn **4** trục. Bật ba ô như hình. Trong **Pickup**, chọn camera vừa mở, thuật toán **Blob** và nguồn theo dõi số 0.
- Ở **Worker fields → Pickup**, nhập giới hạn X/Y của vùng robot có thể gắp, tính bằng tọa độ **robot**. **Pick lead (ms)** là thời gian đo từ khi chương trình chọn vật đến khi đầu hút giữ được vật.
- Ở **Place**, nhập vị trí và góc W cần đặt. Ở **Tool**, khai báo lệnh bật/tắt hút đúng cổng đã đấu. Nếu có cảm biến chân không, chọn tín hiệu phản hồi. Nếu dùng **Timed grip**, đo thời gian hút ổn định.
- Chọn **Safe Z** đủ để đầu hút đi qua thành khay và vật. **Queue travel** và **Queue age** phải đủ cho vật đi từ camera tới cuối vùng gắp. Ví dụ, đi 140 mm ở 35 mm/s đã mất 4 giây. **Identity tolerance** cần lớn hơn sai số theo dõi đã đo và nhỏ hơn nửa khoảng cách ngắn nhất giữa hai vật.

![Ba ô chọn trong Workers và dòng cấu hình cho một robot bốn trục.](assets/oriented-conveyor/workers.png)

## 4. Dạy robot biết đầu hút thực sự ở đâu

Trong **Calibrate**, **Teach** dùng để nhập các lần đo ban đầu. **Check** dùng các lần đo riêng để xem kết quả có đúng không. Với mỗi mục, bấm **Solve** để xem sai số lớn nhất (**Max**). Khi sai số nằm trong dung sai mà chi tiết và khay cho phép, bấm **Apply**.

| Chọn mục | Thao tác trên dây chuyền |
|---|---|
| **R0 · W** | Gắn một điểm đánh dấu lệch tâm trục W. Giữ XYZ cổ tay cố định. Bắt đầu ở W = 0°, rồi xoay W qua một số góc trong phạm vi làm việc. Ghi góc lệnh và XYZ của dấu so với mốc cổ tay. Dùng bốn lần đo để dạy và hai lần khác để kiểm tra. |
| **R0 · Tool 1** | Ở vài tư thế, ghi tọa độ cổ tay robot báo và đo riêng vị trí thực của tâm miệng hút. Nhờ đó phần mềm biết cổ tay phải đến đâu để miệng hút chạm đúng vật. |
| **R0 · I/O 1** | Dùng vật thử. Bật hút, kiểm tra vật được giữ. Tắt hút, kiểm tra vật rời cốc. Ghi kết quả cả hai trạng thái. |
| **R0 · Place** | Jog đầu hút đến đúng chỗ trong khay, xoay W về hướng muốn đặt. Đọc **Position**, bấm **Capture**. Rời điểm đó rồi tiếp cận lại hai lần để kiểm tra. |

## 5. Nối tọa độ ảnh với tọa độ robot

Có **hai phép đo** vì camera nhìn ở đầu vào còn robot gắp ở phía sau. Phép thứ nhất dùng ảnh và thước. Phép thứ hai dùng thước và đầu hút.

### 5a. Trong vùng camera: một điểm trên ảnh nằm ở đâu trên băng tải?

1. Dừng băng tải. Đặt các dấu ở độ cao mặt hút. Chọn **4 dấu trải rộng trong ảnh**, chừa **2 dấu khác** để kiểm tra.
2. Vào **Calibrate → camera0 · Conveyor → Pick marks…**. Bấm vào tâm dấu đầu tiên trên ảnh.
3. Nhập **Conveyor X/Y** đo bằng mm từ gốc ở bước 1, rồi bấm **Add point**. Hai số pixel được ghi tự động.
4. Sau bốn dấu, cửa sổ chuyển sang **Check**. Bấm lần lượt vào hai dấu đã chừa và nhập số đo. Phần mềm trả về bảng kết quả. Xem sai số **Max** rồi bấm **Apply** nếu đạt dung sai.

![Sau khi bấm dấu thứ ba trên ảnh, nhập tọa độ đã đo trên băng tải rồi bấm Add point.](assets/oriented-conveyor/pick-marks.png)

### 5b. Trong vùng gắp: robot phải tới tọa độ nào để chạm đúng dấu?

1. Chọn **3 dấu tạo thành tam giác** trong tầm với của robot và chừa **2 dấu khác** để kiểm tra. Băng tải vẫn dừng.
2. Mở **Calibrate → Conveyor → R0**. Trong **Teach**, thêm một dòng và nhập **Conveyor X/Y/Z** của dấu thứ nhất theo cùng gốc ở bước 1.
3. Jog chậm để tâm miệng hút vừa chạm dấu đó. Yêu cầu đọc **Position** mới, chọn đúng dòng rồi bấm **Capture**. Ba cột **Robot X/Y/Z** được điền từ vị trí đầu hút.
4. Dạy hai dấu còn lại rồi kiểm tra hai dấu riêng trong **Check**. Bấm **Solve** và **Apply**. Nhờ đo cả XYZ, phần mềm xác định được hướng đặt băng tải so với robot.

![Ba cột bên trái là tọa độ của dấu trên băng tải. Ba cột bên phải là vị trí robot khi đầu hút chạm dấu đó.](assets/oriented-conveyor/frame.png)

## 6. Dạy cách đón vật đang chạy và xoay đầu hút

**Tốc độ băng tải.** Đánh dấu hai vạch cố định, cho băng tải chạy ổn định ở tốc độ sản xuất rồi bấm giờ một vật đi giữa hai vạch. Ví dụ, đi **70 mm trong 2 giây** thì nhập **2000** vào **Elapsed ms**, **70** vào **Travel mm**. Trong **Input · Measured speed**, dạy ba lượt, kiểm tra hai lượt mới, rồi **Apply**. Với tốc độ này, sau khi rời camera 2 giây, vật đã đi thêm 70 mm.

![Nhập thời gian bằng mili giây ở cột trái và quãng đường bằng milimét ở cột phải.](assets/oriented-conveyor/belt.png)

**Độ trễ ảnh.** Chỉ đo **input · Delay** sau khi điểm đứng yên đã khớp. Cho dấu chạy qua một mốc cố định. Ở cùng thời điểm đối chiếu, đo dấu thật đi trước vị trí tính từ ảnh bao nhiêu mm theo chiều chạy. Nhập tốc độ và độ lệch có dấu. Ví dụ, đi trước 1,75 mm ở 35 mm/s tương ứng trễ 50 ms. Đo ở vài tốc độ, kiểm tra bằng lượt riêng, rồi đưa băng tải về tốc độ sản xuất đã đo.

**Góc gắp.** Đánh dấu một hướng dễ thấy trên đầu hút. Trong **Object Detector → Objects**, đưa chuột lên nhãn vật để đọc **Angle** sau khi đã ánh xạ ảnh sang băng tải. Dừng băng tải, đưa chính vật đó vào vùng robot và giữ nguyên hướng của nó so với băng tải. Xoay W đến khi dấu trên đầu hút hướng về đầu rộng của vật. Nhập cặp **Conveyor ° / Joint W °** vào **R0 · Conveyor angle → W**. Dạy ba hướng và kiểm tra hai hướng mới, trong đó có trường hợp quay đầu vật 180°.

## 7. Tạo GScript và chạy một vật

1. Trong **R0 · Trial**, thực hiện các chuyển động thử có kiểm soát ở hai đầu vùng gắp và tại khay. Ghi vị trí, góc **muốn đạt** vào **Target** và kết quả **đo thực tế** vào **Actual**. Với Delta X 2 bốn trục, nhập 0 cho U/V. Bấm **Apply** và lưu cấu hình.
2. Mở **G-Script**. Khi **Logic preview** đang bật, bấm **Create preview program** và chạy bản xem trước để kiểm tra trình tự. Chương trình lần lượt chọn đúng mã vật, cập nhật vị trí khi vật chạy, xoay W để gắp, bật hút, nâng lên, đưa về góc đặt đã dạy và nhả vào khay.
3. Để chạy máy, mở lại cấu hình đã kiểm tra, tắt **Logic preview** rồi bấm **Create motion program**. Lưu dự án. Trong **Operate**, chọn đúng chương trình robot vừa tạo.
4. Để trống khay và đầu hút. Mở camera, cho băng tải chạy ổn định ở tốc độ đã đo. Bấm **Start job** rồi cấp **một vật**. Quan sát tâm hút lúc chạm và hướng vật sau khi nhả. Khi một chu kỳ đạt yêu cầu, lấy vật ra khỏi khay trước khi thử lượt tiếp theo.

### Nếu gắp sai, kiểm tra ở đâu trước?

| Bạn thấy gì? | Kiểm tra trước |
|---|---|
| Dừng băng tải mà đầu hút vẫn chạm lệch dấu | Đo lại hai dấu **Check** ở mỗi vùng của bước 5. Kiểm tra mốc chung, độ cao dấu và tâm miệng hút. |
| Đứng yên thì đúng, chạy càng xa camera càng lệch | Đo lại tốc độ khi băng tải có tải, sau đó kiểm tra độ trễ. Camera đầu vào chỉ quan sát được vật trong khung hình. |
| Thấy vật trên ảnh nhưng robot không đón | Xem vật đã hiện **Tracked** chưa, mũi tên có đúng không, rồi kiểm tra vùng gắp, **Queue travel**, **Queue age** và chiều +X. |
| Đặt đúng chỗ nhưng vật quay ngược 180° | Quay vật nửa vòng dưới camera. Nếu mũi tên theo đúng đầu rộng, kiểm tra tiếp cặp góc ở bước 6 và góc W đã dạy ở khay. |
| Chương trình dừng khi đầu hút còn giữ vật | Dừng cell và bộ truyền động băng tải. Kiểm tra đầu hút và khay, rồi vào **Operate → Recovery** để xác nhận vật đang ở đâu trước khi chạy lại. |
